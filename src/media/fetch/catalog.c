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
struct playid {
 const srcentry *source;
 strview id;
 bool live;
 char text[];
};
bool cataloginit(const config *cfg, const char **error) {
 for(strview rest = textfrom(cfg->sources); rest.size;) {
  const size_t source = sourceindex(texttrim(textsplit(&rest, ',')));
  *error = "unknown source in auxline.conf";
  if(source == sourceslen) return false;
  enabled[source] = true;
 }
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
 *track =
 (trackref){.stream = live, .seekable = length, .surelen = length, .identifier = url, .sourcename = textfrom("http"), .title = titleof(url), .uri = url, .length_ms = length};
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
static mediastatus pick(const srcentry *source, strview id, bool live, playid **out) {
 playid *p = *out = malloc(sizeof(*p) + id.size + 1);
 if(!p) return nomemory;
 *p = (playid){.source = source, .live = live};
 p->id = textcopyz(p->text, id);
 return mediaok;
}
mediastatus pickplay(const trackref *track, stopflag *cancel, playid **out, const char **why) {
 const size_t index = sourceindex(track->sourcename);
 const srcentry *source = index < sourceslen && enabled[index] ? &allsources[index] : nullptr, *youtube = allsources;
 if(textis(track->sourcename, "http") || (source && source->media)) return pick(source, track->identifier, track->stream, out);
 if(!source || !enabled[0]) return blame(why, nosource, "source is off");
 char query[512], code[13];
 const int64_t begun = mono_ms();
 const strview isrc = textis(source->name, "spotify") ? spotifyisrc(track->identifier, cancel, code) : track->isrc;
 results *found = nullptr;
 const trackref *match = nullptr;
 mediastatus status;
 if(isrc.size) {
  snprintf(query, sizeof(query), "ytsearch:%.*s", (int)isrc.size, isrc.data);
  if(sourceload(youtube, textfrom(query), false, cancel, begun + 10000, &found, why) == mediaok) match = bestmatch(track, found, true);
 }
 if(!match) {
  resultsfree(found);
  const strview author = textis(track->author, "unknown artist") ? (strview){} : track->author;
  snprintf(query, sizeof(query), "%.*s %.*s", (int)author.size, author.data, (int)track->title.size, track->title.data);
  status = sourceload(youtube, textfrom(query), true, cancel, mono_ms() + 20000, &found, why);
  if(status != mediaok) return status;
  match = bestmatch(track, found, false);
 }
 if(match) {
  const char *name = textis(source->name, "applemusic") ? "apple" : textis(source->name, "amazonmusic") ? "amazon" : source->name.data;
  logline(logdebug, name, "match · %.*s · %s", (int)match->identifier.size, match->identifier.data, log_ms(mono_ms() - begun).text);
  status = pick(youtube, match->identifier, false, out);
 } else {
  status = blame(why, nomatch, "no youtube match");
 }
 resultsfree(found);
 return status;
}
mediastatus resolveplay(const playid *id, uint32_t attempt, stopflag *cancel, strview dub, mediain **out, const char **why) {
 refview media = {.url = id->id};
 mediastatus status = id->source ? findmedia(id->source, id->id, attempt, dub, cancel, mono_ms() + 10000, &media, why) : mediaok;
 if(status != mediaok) return status;
 mediain *input = nullptr;
 status = id->live ? openlive(media.url, cancel, mono_ns() + 8'000'000'000, &input) : media.hls ? hlsstart(media.url, &input) : openhttp(media.url, &input);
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
