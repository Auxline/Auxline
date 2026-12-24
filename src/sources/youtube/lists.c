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
static void oncommand(yyjson_val *command, progress *p) {
 const strview token = jsonfield(yyjson_obj_get(command, "continuationCommand"), "token");
 size_t i, n;
 yyjson_val *item;
 if(token.size < sizeof(p->more) && !*p->more) textcopyz(p->more, token);
 yyjson_arr_foreach(dig(command, "commandExecutorCommand", "commands"), i, n, item) oncommand(item, p);
}
static bool entries(src *s, yyjson_val *items, progress *p) {
 song t;
 size_t i, n;
 yyjson_val *item;
 yyjson_arr_foreach(items, i, n, item) {
  yyjson_val *next = yyjson_obj_get(item, "continuationItemRenderer"), *section = dig(item, "itemSectionRenderer", "contents");
  if(!entries(s, section, p)) return false;
  oncommand(yyjson_obj_get(next, "continuationEndpoint"), p);
  oncommand(dig(next, "button", "buttonRenderer", "command"), p);
  oncommand(dig(item, "continuationItemViewModel", "continuationCommand", "innertubeCommand"), p);
  yyjson_val *video = yyjson_obj_get(item, p->mix ? "playlistPanelVideoRenderer" : "playlistVideoRenderer"), *lockup = yyjson_obj_get(item, "lockupViewModel");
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
 yyjson_doc *doc = p.mix ? ytask(s, ytweb, "next", "playlistId", id, nullptr, video) : ytask(s, ytweb, "browse", "browseId", textfrom(browse), nullptr, (strview){});
 if(!doc) return false;
 yyjson_val *root = yyjson_doc_get_root(doc), *panel = dig(root, "contents", "twoColumnWatchNextResults", "playlist", "playlist"),
            *meta = dig(root, "metadata", "playlistMetadataRenderer");
 yyjson_val *tab = yttab(dig(root, "contents", "twoColumnBrowseResultsRenderer", "tabs")), *list = ytfind(tab, "playlistVideoListRenderer"),
            *header = dig(root, "header", "playlistHeaderRenderer");
 strview name = jsonfield(p.mix ? panel : meta, "title"), author = yttext(yyjson_obj_get(header, "ownerText"), authortext);
 if(!name.size) name = yttext(yyjson_obj_get(p.mix ? panel : header, "title"), nametext);
 if(!name.size) name = textfrom("youtube playlist");
 if(!author.size) author = jsonfield(meta, "ownerName");
 keep(&name, nametext);
 keep(&author, authortext);
 bool ok = begin(s, loadlist) && entries(s, p.mix ? yyjson_obj_get(panel, "contents") : list ? yyjson_obj_get(list, "contents") : dig(tab, "sectionListRenderer", "contents"), &p);
 for(int page = 0; ok && *p.more && page < 3 && s->list->count < listmax; ++page) {
  yyjson_doc_free(doc);
  doc = ytask(s, ytweb, "browse", "continuation", textfrom(p.more), nullptr, (strview){});
  *p.more = 0;
  ok = doc && entries(s, yyjson_obj_get(ytfind(yyjson_doc_get_root(doc), "appendContinuationItemsAction"), "continuationItems"), &p);
 }
 yyjson_doc_free(doc);
 if(!ok) return false;
 if(!s->list->count) return unsupported(s, "no available youtube playlist tracks");
 if(p.mix) snprintf(uri, sizeof(uri), "https://www.youtube.com/watch?v=%.*s&list=%.*s", (int)video.size, video.data, (int)id.size, id.data);
 else snprintf(uri, sizeof(uri), "https://www.youtube.com/playlist?list=%.*s", (int)id.size, id.data);
 s->list->selected = p.picked;
 return addlist(s, name,
                (listinfo){.kind = p.mix ? "mix" : "playlist", .haslen = true, .known_ms = (uint64_t)p.length_ms, .identifier = id, .uri = textfrom(uri), .author = author},
                p.partial || *p.more);
}
static yyjson_val *shelfof(yyjson_val *content, const char *name) {
 size_t i, n;
 yyjson_val *item;
 yyjson_arr_foreach(dig(content, "sectionListRenderer", "contents"), i, n, item)
  if(yyjson_obj_get(item, name)) return yyjson_obj_get(item, name);
 return nullptr;
}
bool ytalbum(src *s, strview id) {
 char nametext[1024], authortext[1024], label[1024], uri[256];
 yyjson_doc *doc = ytask(s, ytremix, "browse", "browseId", id, nullptr, (strview){});
 if(!doc) return false;
 yyjson_val *layout = dig(yyjson_doc_get_root(doc), "contents", "twoColumnBrowseResultsRenderer"),
            *header = shelfof(yttab(yyjson_obj_get(layout, "tabs")), "musicResponsiveHeaderRenderer");
 const strview name = yttext(yyjson_obj_get(header, "title"), nametext), author = yttext(yyjson_obj_get(header, "straplineTextOne"), authortext),
               art = ytimage(dig(header, "thumbnail", "musicThumbnailRenderer", "thumbnail"));
 strview type = yttext(yyjson_obj_get(header, "subtitle"), label);
 size_t seen, i;
 uint64_t length = 0;
 yyjson_val *item;
 bool ok = begin(s, loadlist);
 yyjson_arr_foreach(yyjson_obj_get(shelfof(yyjson_obj_get(layout, "secondaryContents"), "musicShelfRenderer"), "contents"), i, seen, item) {
  song t;
  if(!ok || s->list->count == listmax || !ytrow(yyjson_obj_get(item, "musicResponsiveListItemRenderer"), &t)) continue;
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
 yyjson_doc_free(doc);
 return ok;
}
static bool queuesongs(src *s, yyjson_val *panel, strview skip, strview author, strview art, size_t max, bool *partial) {
 char text[1024];
 size_t i, n;
 yyjson_val *item;
 yyjson_arr_foreach(yyjson_obj_get(panel, "contents"), i, n, item) {
  yyjson_val *node = yyjson_obj_get(item, "playlistPanelVideoRenderer");
  song t;
  if(s->list->count == max || !ytvideo(node, &t) || yyjson_obj_get(node, "unplayableText")) {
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
 yyjson_doc *doc = ytask(s, ytremix, "next", "playlistId", playlist, params, video);
 yyjson_val *panel = ytfind(yyjson_doc_get_root(doc), "playlistPanelRenderer");
 bool ok = doc;
 for(int page = 0; ok; ++page) {
  ok = queuesongs(s, panel, skip, author, art, max, partial);
  const strview token = jsonfield(yyjson_obj_get(yyjson_arr_get_first(yyjson_obj_get(panel, "continuations")), "nextRadioContinuationData"), "continuation");
  if(!ok || !token.size || token.size >= sizeof(more) || page == 3 || s->list->count >= (skip.size ? 1 : max)) {
   *partial |= token.size;
   break;
  }
  textcopyz(more, token);
  yyjson_doc_free(doc);
  doc = ytask(s, ytremix, "next", "continuation", textfrom(more), nullptr, (strview){});
  ok = doc;
  panel = dig(yyjson_doc_get_root(doc), "continuationContents", "playlistPanelContinuation");
 }
 yyjson_doc_free(doc);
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
 yyjson_doc *doc = ytask(s, ytremix, "browse", "browseId", channel, nullptr, (strview){});
 if(!doc) return false;
 yyjson_val *headers = yyjson_obj_get(yyjson_doc_get_root(doc), "header"), *header = yyjson_obj_get(headers, "musicImmersiveHeaderRenderer");
 if(!header) header = yyjson_obj_get(headers, "musicResponsiveHeaderRenderer");
 yyjson_val *go = dig(header, radio ? "startRadioButton" : "playButton", "buttonRenderer", "navigationEndpoint"), *watch = yyjson_obj_get(go, "watchEndpoint");
 if(!watch) watch = yyjson_obj_get(go, "watchPlaylistEndpoint");
 strview name = yttext(yyjson_obj_get(header, "title"), nametext), art = ytimage(dig(header, "thumbnail", "musicThumbnailRenderer", "thumbnail")),
         id = jsonfield(dig(header, "subscriptionButton", "subscribeButtonRenderer"), "channelId");
 strview list = jsonfield(watch, "playlistId"), params = jsonfield(watch, "params"), video = jsonfield(watch, "videoId");
 keep(&name, nametext);
 keep(&art, arttext);
 keep(&id, idtext);
 keep(&list, listtext);
 keep(&params, paramstext);
 keep(&video, vidtext);
 yyjson_doc_free(doc);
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
