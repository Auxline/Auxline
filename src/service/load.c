// SPDX-License-Identifier: Apache-2.0
#include "service/service.h"
static int worker(void *data) {
 Service *s= data;
 mlock(&s->lock);
 for(;;) {
  struct timespec until;
  tsget(&until, utc);
  until.sec+= 5;
  ++s->idle;
  while(!s->todo && cndtill(&s->ready, &s->lock, &until) == thok) {}
  --s->idle;
  if(!s->todo) break;
  job *j= s->todo;
  s->todo= j->next;
  --s->queued;
  ++s->active;
  munlock(&s->lock);
  j->work(j);
  mlock(&s->lock);
  --s->active;
  j->next= s->finished;
  s->finished= j;
  svcwake(s);
 }
 --s->threads;
 munlock(&s->lock);
 return 0;
}
void jobadd(Service *s, job *j) {
 mlock(&s->lock);
 if(s->todo) s->last->next= j;
 else s->todo= j;
 s->last= j;
 thrd thread;
 if(++s->queued > s->idle && s->threads < 64) {
  thnew(&thread, worker, s);
  thfree(thread);
  ++s->threads;
 }
 munlock(&s->lock);
 cndwake(&s->ready);
}
void jobsend(Service *s) {
 mlock(&s->lock);
 job *j= s->finished;
 s->finished= nullptr;
 munlock(&s->lock);
 while(j) {
  job *next= j->next;
  j->done(j);
  j= next;
 }
}
typedef struct loadjob {
 job job;
 Service *service;
 wsreply *reply;
 const srcentry *source;
 results *found;
 const char *why;
 mstatus status;
 stopflag cancel;
 i64 begun;
 bool ran;
 uz size;
 char id[];
} loadjob;
static void addinfo(json *b, const results *load) {
 const listinfo *c= &load->list;
 const struct {
  const char *key;
  strview value;
 } fields[]= {{"kind", textfrom(c->kind ? c->kind : "")}, {"identifier", c->ident}, {"uri", c->uri}, {"artworkUrl", c->arturl}, {"author", c->author}, {"authorUrl", c->authorurl}};
 add(b, "\"collection\":{\"sourceName\":");
 quote(b, c->srcname);
 add(b, ",\"loadedTracks\":%zu", load->count);
 for(uz i= 0; i < countof(fields); ++i)
  if(fields[i].value.size) pair(b, fields[i].key, fields[i].value);
 if(c->hastotal) add(b, ",\"totalTracks\":%lu", c->alltracks);
 add(b, ",\"partial\":%s", yes(load->partial));
 if(c->haslen) add(b, ",\"loadedDurationMs\":%lu", c->knownms);
 add(b, "}");
}
static void addload(json *b, const results *load) {
 if(!load || !load->count) {
  add(b, "{\"loadType\":\"empty\",\"data\":null}");
  return;
 }
 if(load->type == loadtrack) {
  add(b, "{\"loadType\":\"track\",\"data\":");
  puttrack(b, load->tracks, (strview){}, true, (strview){});
  add(b, "}");
  return;
 }
 const bool playlist= load->type == loadlist;
 if(playlist) {
  add(b, "{\"loadType\":\"playlist\",\"data\":{\"info\":{\"selectedTrack\":%d,\"name\":", load->selected);
  quote(b, load->list.name);
  add(b, "},\"pluginInfo\":{");
  addinfo(b, load);
  add(b, "},\"tracks\":[");
 } else {
  add(b, "{\"loadType\":\"search\",\"data\":[");
 }
 for(uz i= 0; i < load->count; ++i) {
  if(i) add(b, ",");
  puttrack(b, &load->tracks[i], (strview){}, false, (strview){});
 }
 add(b, playlist ? "]}}" : "]}");
}
static const char *errtext(mstatus status, const char *why) {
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
 char *param= id + strcspn(id, "?#");
 while(*param == '?' || *param == '&') {
  char *end= param + 1 + strcspn(param + 1, "&#");
  if(strncmp(param + 1, "si=", 3) && strncmp(param + 1, "drli=", 5) && !(end - param == 8 && !strncmp(param + 1, "list=LM", 7))) param= end;
  else if(*end == '&') memmove(param + 1, end + 1, strlen(end + 1) + 1);
  else memmove(param, end, strlen(end) + 1);
 }
 return id;
}
static void work(job *j) {
 loadjob *l= (loadjob *)j;
 l->ran= !gaveup(&l->cancel);
 if(l->ran) l->status= catload(l->source, (strview){l->id, l->size}, &l->cancel, &l->found, &l->why);
}
static void done(job *j) {
 loadjob *l= (loadjob *)j;
 const i64 ms= monoms() - l->begun;
 const bool empty= l->status == nomatch || l->status == nosource;
 json b= {};
 ++*(l->ran ? &l->service->processed : &l->service->skipped);
 mettime(metresolve, ms);
 if(l->status == mediaok) logline(logdebug, "load", "%s · %zu track%s · %s", logid(l->id), l->found->count, l->found->count == 1 ? "" : "s", logms(ms).text);
 else if(!gaveup(&l->cancel)) logline(empty ? logdebug : logwarn, "load", "failed · %s · %s", logid(l->id), l->why);
 if(l->status == mediaok || empty) addload(&b, l->found);
 else add(&b, "{\"loadType\":\"error\",\"data\":{\"message\":\"%s\",\"severity\":\"fault\",\"cause\":\"load failed\",\"causeStackTrace\":\"\"}}", errtext(l->status, l->why));
 replyjson(l->reply, &b);
 resfree(l->found);
 free(l);
}
static void gone(void *data) { cancelnow(&((loadjob *)data)->cancel); }
void onload(Service *s, const wsreq *req, wsreply *reply) {
 char text[2048];
 strview id;
 const srcentry *source;
 if(!querytext(req->query, "identifier", text, sizeof(text), &id)) {
  ++s->rejected;
  replybad(reply, 400, "missing or invalid identifier", req->path);
  return;
 }
 if(!cathit(id, &source)) {
  json b= {};
  ++s->rejected;
  addload(&b, nullptr);
  replyjson(reply, &b);
  return;
 }
 loadjob *l= malloc(sizeof(*l) + id.size + 1);
 *l= (loadjob){.job= {.work= work, .done= done}, .service= s, .reply= reply, .source= source, .status= cancelled, .why= "load failed", .begun= monoms(), .size= id.size};
 textcopyz(l->id, id);
 ++s->accepted;
 replyquit(reply, gone, l);
 jobadd(s, &l->job);
}
