// SPDX-License-Identifier: Apache-2.0
#include "catalog.h"
#include "config.h"
#include "../codec/demux.h"
#include "clock.h"
#include "log.h"
#include "metrics.h"
#include "source.h"
#include <stddefer.h>
#include <stdio.h>
static bool enabled[sourceslen + 1];
static unsigned first, skip;
struct playid {
 const srcentry *source;
 strview id;
 bool live;
 unsigned tried;
 char text[];
};
bool cataloginit(const config *cfg, const char **error) {
 for(strview rest = textfrom(cfg->sources); rest.size;) {
  const size_t source = sourceindex(texttrim(textsplit(&rest, ',')));
  *error = "unknown source in auxline.conf";
  if(source == sourceslen) return false;
  enabled[source] = true;
 }
 first = cfg->playback && cfg->playback[0] == 'd' ? 4 : 0, skip = cfg->arl && *cfg->arl && cfg->dzkey && strlen(cfg->dzkey) == 16 ? 0 : 16;
 enabled[sourceslen] = cfg->http;
 *error = "unknown youtube client in auxline.conf";
 return sourcesinit(cfg);
}
size_t catalognames(strview *names) {
 size_t count = 0;
 if(enabled[sourceslen]) names[count++] = textfrom("http");
 for(size_t i = 0; i < sourceslen; ++i)
  if(enabled[i]) names[count++] = allsources[i].name;
 return count;
}
bool cataloghit(strview id, const srcentry **out) {
 weburl url;
 const bool link = urlparse(id, &url);
 *out = nullptr;
 for(size_t i = 0; i < sourceslen; ++i) {
  const srcentry *s = &allsources[i];
  bool ours = link && sourceowns(s, textfrom(url.host));
  for(size_t k = 0; k < _Countof(s->prefixes) && s->prefixes[k]; ++k) ours |= textstarts(id, s->prefixes[k]);
  if(!ours) continue;
  *out = s;
  return enabled[i];
 }
 return link && enabled[sourceslen];
}
static strview titleof(strview url) {
 urlhost(&url);
 strview path = urlpath(&url), name = path;
 while(path.size) name = textsplit(&path, '/');
 return name.size ? name : textfrom("untitled stream");
}
static mediastatus httpload(strview url, stopflag *cancel, trackref *track, const char **why) {
 mediain *input = nullptr;
 mediademux *demuxer = nullptr;
 defer inputfree(input);
 defer demuxclose(demuxer);
 mediastatus status = openhttp(url, &input);
 if(status == mediaok) {
  input->cancel = cancel;
  input->deadline_ns = mono_ns() + 30'000'000'000;
  status = demuxopen(input, 0, &demuxer);
 }
 const bool live = status == nosource || status == noaccess;
 if(live) {
  inputfree(input);
  input = nullptr;
  status = openlive(url, cancel, mono_ns() + 8'000'000'000, &input);
  if(status == mediaok) status = demuxopen(input, 0, &demuxer);
 }
 if(status != mediaok) return blame(why, status, "could not open http media");
 const int64_t length = live ? 0 : demuxinfo(demuxer)->duration_ms;
 *track = (trackref){.stream = live, .seekable = length, .identifier = url, .sourcename = textfrom("http"), .title = titleof(url), .uri = url, .length_ms = length};
 return mediaok;
}
mediastatus catalogload(const srcentry *source, strview id, stopflag *cancel, results **out, const char **why) {
 const size_t index = source ? (size_t)(source - allsources) : sourceslen;
 trackref track;
 mediastatus status = source ? sourceload(source, id, false, cancel, mono_ms() + 10000, out, why) : httpload(id, cancel, &track, why);
 if(status == mediaok && !source) {
  *out = resultsnew(loadtrack);
  if(!*out || !addtrack(*out, &track)) status = nomemory;
 }
 metricload(index, status, *out && (*out)->count ? (*out)->type : loadempty);
 return status;
}
static mediastatus pick(const srcentry *source, strview id, bool live, unsigned tried, playid **out) {
 playid *p = *out = malloc(sizeof(*p) + id.size + 1);
 if(!p) return nomemory;
 return *p = (playid){.source = source, .live = live, .tried = tried}, p->id = textcopyz(p->text, id), mediaok;
}
mediastatus pickplay(const trackref *track, mediastatus failed, stopflag *cancel, playid **out, const char **why) {
 unsigned tried = skip, backup = *out != nullptr;
 const size_t index = sourceindex(track->sourcename);
 const srcentry *own = index < sourceslen && enabled[index] ? &allsources[index] : nullptr;
 if(backup) tried |= (*out)->tried, free(*out), *out = nullptr;
 else if(textis(track->sourcename, "http") || (own && own->media && !(index == 4 && skip))) return pick(own, track->identifier, track->stream, own ? 1U << index : 0, out);
 else if(!own) return blame(why, nosource, "source is off");
 else *why = "no playback match", failed = nomatch;
 char query[512], code[13];
 const int64_t begun = mono_ms();
 strview isrc = track->isrc, author = textis(track->author, "unknown artist") ? (strview){} : track->author;
 if(!isrc.size && textis(track->sourcename, "spotify") && ((enabled[0] && !(tried & 1)) || (enabled[4] && !(tried & 16)))) isrc = spotifyisrc(track->identifier, cancel, code);
 mediastatus status = failed;
 for(size_t i = 0, at = first; i < 2 && !gaveup(cancel); ++i, at = 4 - at) {
  if(tried & 1U << at || !enabled[at]) continue;
  tried |= 1U << at;
  const srcentry *source = &allsources[at];
  if(backup) logline(logwarn, track->sourcename.data, "%s · trying %s", *why, source->name.data);
  const trackref *match = nullptr;
  for(size_t q = isrc.size ? 0 : 1; q < 2 && !match && !gaveup(cancel); ++q) {
   results *found = nullptr;
   if(q) snprintf(query, sizeof(query), "%.*s %.*s", (int)author.size, author.data, (int)track->title.size, track->title.data);
   else snprintf(query, sizeof(query), at ? "deezer:track/isrc:%.*s" : "ytsearch:%.*s", (int)isrc.size, isrc.data);
   status = sourceload(source, textfrom(query), q != 0, cancel, mono_ms() + (q ? 20000 : 10000), &found, why);
   if(status == mediaok) match = bestmatch(track, found, !q);
   if(match) status = pick(source, match->identifier, false, tried, out);
   if(match && status == mediaok && !backup)
    logline(logdebug, track->sourcename.data, "match · %s · %s · %s", source->name.data, match->identifier.data, log_ms(mono_ms() - begun).text);
   resultsfree(found);
  }
  if(match) return status;
  if(status == mediaok) status = blame(why, nomatch, "no playback match");
 }
 return status;
}
mediastatus resolveplay(const playid *id, uint32_t attempt, stopflag *cancel, strview dub, mediain **out, const char **why) {
 refview media = {.url = id->id};
 mediastatus status = id->source ? findmedia(id->source, id->id, attempt, dub, cancel, mono_ms() + 10000, &media, why) : mediaok;
 if(status != mediaok) return status;
 mediain *input = nullptr;
 status = id->live ? openlive(media.url, cancel, mono_ns() + 8'000'000'000, &input) : media.hls ? hlsstart(media.url, &input) : openhttp(media.url, &input);
 if(status == mediaok && media.stripe[0]) status = wrapstripe(&input, textfrom(media.stripe), media.dzkey);
 if(id->source) textfree(media.url);
 if(status != mediaok) {
  inputfree(input);
  return blame(why, status, "could not open media");
 }
 input->cancel = cancel;
 input->deadline_ns = 0;
 *out = input;
 return mediaok;
}
