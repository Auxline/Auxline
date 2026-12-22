// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "config.h"
#include "../playback/deck.h"
#include "../protocol/writer.h"
#include "stats.h"
#include "server.h"
#include <threads.h>
#include <yyjson.h>
typedef struct job {
 struct job *next;
 void (*work)(struct job *j);
 void (*done)(struct job *j);
} job;
typedef struct sess {
 struct sess *next;
 char id[33], user[21];
 bool v1, resuming;
 uint64_t connection;
 int64_t dropped_ms, timeout_s;
 struct held *held, **tail;
} sess;
typedef struct player {
 struct player *next;
 sess *owner;
 plr *now;
 Deck *deck;
 struct livelyrics *lyrics;
 int64_t sentat, lost_ms;
 uint64_t played, sought;
 bool advance, ready, lost;
} player;
typedef struct Service {
 const config *config;
 wsserver *server;
 sess *sessions;
 player *players;
 struct migration *migration;
 atomic_bool events, stopping;
 uint64_t trackgens, voicegens, lyricsids;
 int64_t nextstats, lyricswait;
 mtx_t lock;
 cnd_t ready;
 job *todo, *last, *finished;
 size_t threads, idle, active, queued;
 thrd_t workers[64];
 uint64_t accepted, rejected, processed, skipped;
} Service;
[[nodiscard]] Service *servicenew(const config *config, const char **error);
void servicefree(Service *s);
void servicewake(Service *s);
void servicetick(Service *s);
void servicehttp(Service *s, const wsreq *req, wsreply *reply);
unsigned servicews(Service *s, const wsreq *req, const char **body);
uint16_t serviceopen(Service *s, uint64_t id, const wsreq *req);
void serviceend(Service *s, uint64_t id);
void jobadd(Service *s, job *j);
void jobsfinish(Service *s);
void jobsstop(Service *s);
sess *sessfind(Service *s, strview id);
void sessprune(Service *s, int64_t now);
void sessfree(Service *s, sess *c);
void deliver(Service *s, sess *c, json *b);
void sendstats(Service *s, int64_t now);
player *playerfind(Service *s, const sess *c, strview guild);
const char *playerpatch(Service *s, sess *c, strview guild, strview body, bool keep, unsigned *status);
bool commitplayer(Service *s, sess *c, player *p, plr *next);
void playerdrop(player *p, bool announce);
void playerstick(Service *s, int64_t now);
void addplayer(json *b, const plr *p);
void addstats(Service *s, json *b, bool v1, bool event);
bool idvalid(strview id);
bool querytext(strview query, const char *key, char *out, size_t cap, strview *value);
void replyerror(wsreply *reply, unsigned status, const char *message, strview path);
void replyjson(wsreply *reply, json *b);
void loadtracks(Service *s, const wsreq *req, wsreply *reply);
void lyricsload(Service *s, const wsreq *req, wsreply *reply);
unsigned lyricssub(Service *s, player *p, bool on);
void lyricsfree(struct livelyrics *live);
void lyricstick(Service *s);
void migratego(Service *s, sess *c, strview guild, const wsreq *req, wsreply *reply);
bool migrating(const Service *s, const sess *c, strview guild);
void migratetick(Service *s, int64_t now);
void migrateend(Service *s, unsigned status, const char *text);
