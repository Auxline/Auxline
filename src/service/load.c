// SPDX-License-Identifier: Apache-2.0
#include "../media/fetch/catalog.h"
#include "clock.h"
#include "log.h"
#include "metrics.h"
#include "service.h"
typedef struct loadjob {
 job job;
 Service *service;
 wsreply *reply;
 const srcentry *source;
 results *found;
 const char *why;
 mediastatus status;
 stopflag cancel;
 int64_t begun;
 bool v1, ran;
 size_t size;
 char id[];
} loadjob;
static void addinfo(json *b, const results *load) {
 const listinfo *c = &load->list;
 const struct {
  const char *key;
  strview value;
 } fields[] = {
 {"kind", textfrom(c->kind ? c->kind : "")}, {"identifier", c->identifier}, {"uri", c->uri}, {"artworkUrl", c->artworkurl}, {"author", c->author}, {"authorUrl", c->authorurl}};
 add(b, "\"collection\":{\"sourceName\":");
 quote(b, c->sourcename);
 add(b, ",\"loadedTracks\":%zu", load->count);
 for(size_t i = 0; i < _Countof(fields); ++i) {
  if(!fields[i].value.size) continue;
  add(b, ",\"%s\":", fields[i].key);
  quote(b, fields[i].value);
 }
 if(c->hastotal) add(b, ",\"totalTracks\":%" PRIu64, c->totaltracks);
 add(b, ",\"partial\":%s", yes(load->partial));
 if(c->haslen) add(b, ",\"loadedDurationMs\":%" PRIu64, c->known_ms);
 add(b, "}");
}
static void addload(json *b, const results *load) {
 if(!load || !load->count) {
  add(b, "{\"loadType\":\"empty\",\"data\":null}");
  return;
 }
 if(load->type == loadtrack) {
  add(b, "{\"loadType\":\"track\",\"data\":");
  writetrack(b, load->tracks, (strview){}, true, (strview){});
  add(b, "}");
  return;
 }
 const bool playlist = load->type == loadlist;
 if(playlist) {
  add(b, "{\"loadType\":\"playlist\",\"data\":{\"info\":{\"selectedTrack\":%d,\"name\":", load->selected);
  quote(b, load->list.name);
  add(b, "},\"pluginInfo\":{");
  addinfo(b, load);
  add(b, "},\"tracks\":[");
 } else {
  add(b, "{\"loadType\":\"search\",\"data\":[");
 }
 for(size_t i = 0; i < load->count; ++i) {
  if(i) add(b, ",");
  writetrack(b, &load->tracks[i], (strview){}, false, (strview){});
 }
 add(b, playlist ? "]}}" : "]}");
}
static const char *errtext(mediastatus status, const char *why) {
 switch(status) {
 case nonetwork:
 case timedout: return "source request failed";
 case noaccess: return why;
 case badmedia: return "bad source data";
 default: return "source failed to load";
 }
}
static char *logid(char *id) {
 if(strncmp(id, "https://", 8) && strncmp(id, "http://", 7)) return id;
 char *param = strpbrk(id, "?#");
 while(param && (*param == '?' || *param == '&')) {
  char *end = param + 1 + strcspn(param + 1, "&#");
  if(strncmp(param + 1, "si=", 3) && strncmp(param + 1, "drli=", 5) && !(end - param == 8 && !strncmp(param + 1, "list=LM", 7))) param = end;
  else if(*end == '&') memmove(param + 1, end + 1, strlen(end + 1) + 1);
  else memmove(param, end, strlen(end) + 1);
 }
 return id;
}
static void work(job *j) {
 loadjob *l = (loadjob *)j;
 l->ran = !gaveup(&l->cancel);
 if(l->ran) l->status = catalogload(l->source, (strview){l->id, l->size}, &l->cancel, &l->found, &l->why);
}
static void done(job *j) {
 loadjob *l = (loadjob *)j;
 const int64_t ms = mono_ms() - l->begun;
 const bool empty = l->status == nomatch || l->status == nosource;
 json b = {};
 ++*(l->ran ? &l->service->processed : &l->service->skipped);
 metrictime(metricresolve, ms);
 if(l->status == mediaok) {
  logline(logdebug, "load", "%s · %zu track%s · %s", logid(l->id), l->found->count, l->found->count == 1 ? "" : "s", log_ms(ms).text);
 } else if(!gaveup(&l->cancel)) {
  logline(empty ? logdebug : logwarn, "load", "failed · %s · %s", logid(l->id), l->why);
 }
 if(l->status == mediaok || empty) addload(&b, l->found);
 else add(&b, "{\"loadType\":\"error\",\"data\":{\"message\":\"%s\",\"severity\":\"fault\",\"cause\":\"load failed\",\"causeStackTrace\":\"\"}}", errtext(l->status, l->why));
 replyjson(l->reply, &b);
 resultsfree(l->found);
 free(l);
}
static void gone(void *data) { cancelnow(&((loadjob *)data)->cancel); }
void loadtracks(Service *s, const wsreq *req, wsreply *reply) {
 char text[2048];
 strview id;
 const srcentry *source;
 if(!querytext(req->query, "identifier", text, sizeof(text), &id)) {
  ++s->rejected;
  replyerror(reply, 400, "missing or invalid identifier", req->path);
  return;
 }
 const bool known = cataloghit(id, &source);
 loadjob *l = known ? malloc(sizeof(*l) + id.size + 1) : nullptr;
 if(!l) {
  json b = {};
  s->rejected += !known;
  addload(&b, nullptr);
  replyjson(reply, &b);
  return;
 }
 *l =
 (loadjob){.job = {.work = work, .done = done}, .service = s, .reply = reply, .source = source, .status = cancelled, .why = "out of memory", .begun = mono_ms(), .size = id.size};
 textcopyz(l->id, id);
 ++s->accepted;
 replyabort(reply, gone, l);
 jobadd(s, &l->job);
}
