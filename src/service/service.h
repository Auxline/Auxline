// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "config.h"
#include "../playback/deck.h"
#include "../protocol/writer.h"
#include "server.h"
#include <threads.h>
#include "jval.h"
typedef struct job {
 struct job *next;
 void (*work)(struct job *j);
 void (*done)(struct job *j);
} job;
typedef struct sess {
 struct sess *next;
 char id[33], user[21];
 bool resuming;
 uint64_t connid;
 int64_t droppedms, waits;
 struct held *held, **tail;
} sess;
typedef struct player {
 struct player *next;
 sess *owner;
 plr *now;
 Deck *deck;
 struct livelrc *lyrics;
 int64_t sentat, lostms;
 uint64_t played, sought;
 bool advance, ready, lost;
} player;
typedef struct Service {
 const config *config;
 wsserver *server;
 sess *sessions;
 player *players;
 struct migjob *migjob;
 atomic_bool events, stopping;
 uint64_t trackgens, vgens, lrcids;
 int64_t nextstats;
 mtx_t lock;
 cnd_t ready;
 job *todo, *last, *finished;
 size_t threads, idle, active, queued;
 uint64_t accepted, rejected, processed, skipped;
} Service;
typedef struct statssnap {
 int64_t upms;
 uint64_t free, used, allocated, resv;
 int cores;
 double sysload, cpuload;
} statssnap;
statssnap statstick(void);
void uptick(int64_t now);
static inline bool stopping(const void *s) { return atomic_load_explicit(&((const Service *)s)->stopping, memory_order_relaxed); }
[[nodiscard]] Service *svcnew(const config *config, const char **error);
void svcfree(Service *s);
void svcwake(Service *s);
void svctick(Service *s);
void svchttp(Service *s, const wsreq *req, wsreply *reply);
unsigned servicews(const wsreq *req, const char **body);
void svcopen(Service *s, uint64_t id, const wsreq *req);
void svcend(Service *s, uint64_t id);
void jobadd(Service *s, job *j);
void jobsend(Service *s);
void jobsstop(Service *s);
sess *sessfind(Service *s, strview id);
void sessprune(Service *s, int64_t now);
void sessfree(Service *s, sess *c);
void deliver(Service *s, sess *c, json *b);
void sendstats(Service *s, int64_t now);
player *plrfind(Service *s, const sess *c, strview guild);
const char *plrpatch(Service *s, sess *c, strview guild, jdoc *doc, bool keep);
void plrcommit(Service *s, sess *c, player *p, plr *next);
void plrdrop(player *p, bool announce);
void plrstick(Service *s, int64_t now);
void addplr(json *b, const plr *p);
void addstats(Service *s, json *b, bool event);
bool idvalid(strview id);
bool querytext(strview query, const char *key, char *out, size_t cap, strview *value);
void replybad(wsreply *reply, unsigned status, const char *message, strview path);
void replyjson(wsreply *reply, json *b);
void onload(Service *s, const wsreq *req, wsreply *reply);
void lrcload(Service *s, const wsreq *req, wsreply *reply);
void lrcsub(Service *s, player *p, bool on);
void lrcfree(struct livelrc *live);
void lrctick(Service *s);
void miggo(Service *s, sess *c, strview guild, const wsreq *req, wsreply *reply);
bool migbusy(const Service *s, const sess *c, strview guild);
void migtick(Service *s, int64_t now);
void migend(Service *s, unsigned status, const char *text);
