// SPDX-License-Identifier: Apache-2.0
#include "catalog.h"
#include "config.h"
#include "clock.h"
#include "log.h"
#include "service/metrics.h"
#include "source.h"
#include <stdio.h>
static bool enabled[srcslen];
static unsigned first, skip;
struct playid {
 const srcentry *source;
 strview id;
 unsigned tried;
 char text[];
};
bool catinit(const config *cfg, const char **error) {
 for(strview rest= textfrom(cfg->sources); rest.size;) {
  const size_t source= srcindex(texttrim(textsplit(&rest, ',')));
  *error= "unknown source in auxline.conf";
  if(source == srcslen) return false;
  enabled[source]= true;
 }
 first= cfg->playback[0] == 'd' ? 4 : 0, skip= *cfg->arl && *cfg->dzkey ? 0 : 16;
 *error= "unknown youtube client in auxline.conf";
 return srcsinit(cfg);
}
size_t catnames(strview *names) {
 size_t count= 0;
 for(size_t i= 0; i < srcslen; ++i)
  if(enabled[i]) names[count++]= allsrc[i].name;
 return count;
}
bool cathit(strview id, const srcentry **out) {
 weburl url;
 const bool link= urlparse(id, &url);
 for(size_t i= 0; i < srcslen; ++i) {
  const srcentry *s= &allsrc[i];
  bool ours= link && srcowns(s, textfrom(url.host));
  for(size_t k= 0; k < _Countof(s->prefixes) && s->prefixes[k]; ++k) ours|= begins(id, s->prefixes[k]);
  if(!ours) continue;
  *out= s;
  return enabled[i];
 }
 return false;
}
mstatus catload(const srcentry *source, strview id, stopflag *cancel, results **out, const char **why) {
 const mstatus status= srcload(source, id, false, cancel, monoms() + 10000, out, why);
 metload((size_t)(source - allsrc), status, *out && (*out)->count ? (*out)->type : loadempty);
 return status;
}
static playid *pick(const srcentry *source, strview id, unsigned tried) {
 playid *p= malloc(sizeof(*p) + id.size + 1);
 return *p= (playid){.source= source, .tried= tried}, p->id= textcopyz(p->text, id), p;
}
mstatus pickplay(const trackref *track, mstatus failed, stopflag *cancel, playid **out, const char **why) {
 unsigned tried= skip, backup= *out != nullptr;
 const size_t index= srcindex(track->srcname);
 const srcentry *own= index < srcslen && enabled[index] ? &allsrc[index] : nullptr;
 if(backup) tried|= (*out)->tried, free(*out), *out= nullptr;
 else if(own && own->media && !(index == 4 && skip)) return *out= pick(own, track->ident, 1U << index), mediaok;
 else if(!own) return blame(why, nosource, "source is off");
 else *why= "no playback match", failed= nomatch;
 char query[512], code[13];
 const int64_t begun= monoms();
 strview isrc= track->isrc, author= textis(track->author, "unknown artist") ? (strview){} : track->author;
 if(!isrc.size && textis(track->srcname, "spotify") && ((enabled[0] && !(tried & 1)) || (enabled[4] && !(tried & 16)))) isrc= spotisrc(track->ident, cancel, code);
 mstatus status= failed;
 for(size_t i= 0, at= first; i < 2 && !gaveup(cancel); ++i, at= 4 - at) {
  if(tried & 1U << at || !enabled[at]) continue;
  tried|= 1U << at;
  const srcentry *source= &allsrc[at];
  if(backup) logline(logwarn, track->srcname.data, "%s · trying %s", *why, source->name.data);
  const trackref *match= nullptr;
  for(size_t q= isrc.size ? 0 : 1; q < 2 && !match && !gaveup(cancel); ++q) {
   results *found= nullptr;
   if(q) snprintf(query, sizeof(query), "%.*s %.*s", (int)author.size, author.data, (int)track->title.size, track->title.data);
   else snprintf(query, sizeof(query), at ? "deezer:track/isrc:%.*s" : "ytsearch:%.*s", (int)isrc.size, isrc.data);
   status= srcload(source, textfrom(query), q != 0, cancel, monoms() + (q ? 20000 : 10000), &found, why);
   if(status == mediaok) match= bestmatch(track, found, !q);
   if(match) *out= pick(source, match->ident, tried);
   if(match && !backup) logline(logdebug, track->srcname.data, "match · %s · %s · %s", source->name.data, match->ident.data, logms(monoms() - begun).text);
   resfree(found);
  }
  if(match) return status;
  if(status == mediaok) status= blame(why, nomatch, "no playback match");
 }
 return status;
}
mstatus playsrc(const playid *id, uint32_t attempt, stopflag *cancel, strview dub, mediain **out, const char **why) {
 refview media= {};
 const mstatus status= findmedia(id->source, id->id, attempt, dub, cancel, monoms() + 10000, &media, why);
 if(status != mediaok) return status;
 *out= media.hls ? hlsstart(media.url) : openhttp(media.url);
 (*out)->cancel= cancel;
 if(media.stripe[0]) *out= wrapstrip(*out, textfrom(media.stripe), media.dzkey);
 return mediaok;
}
