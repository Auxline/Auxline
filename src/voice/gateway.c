// SPDX-License-Identifier: Apache-2.0
#include "json.h"
#include "voice/voice.h"
static constexpr i64 second= 1'000'000'000;
bool vdead(u16 code) { return code == 4004 || code == 4006 || code == 4014 || code == 4021 || code == 4022; }
const char *vwhy(u16 code) {
 switch(code) {
 case 4001: return "unknown opcode";
 case 4002: return "failed to decode payload";
 case 4003: return "not authenticated";
 case 4004: return "authentication failed";
 case 4005: return "already authenticated";
 case 4006: return "session no longer valid";
 case 4009: return "session timeout";
 case 4011: return "server not found";
 case 4012: return "unknown protocol";
 case 4014: return "disconnected from channel";
 case 4015: return "voice server crashed";
 case 4016: return "unknown encryption mode";
 case 4017: return "dave protocol required";
 case 4020: return "bad request";
 case 4021: return "rate limited";
 case 4022: return "call terminated";
 default: return "closed";
 }
}
[[gnu::format(printf, 2, 3)]] static void say(vconn *v, const char *format, ...) {
 char text[256];
 vlist args;
 vstart(args, format);
 const int n= vsnprintf(text, sizeof(text), format, args);
 vend(args);
 wsput(v->ws, 1, text, (uz)n);
}
void gwspeak(vconn *v, bool on) {
 v->speaking= on;
 say(v, "{\"op\":5,\"d\":{\"speaking\":%d,\"delay\":0,\"ssrc\":%u}}", on, v->ssrc);
 wsflush(v->ws);
}
void davereply(vconn *v, int op, int id) { say(v, "{\"op\":%d,\"d\":{\"transition_id\":%d}}", op, id); }
void davesend(vconn *v, u8 op, const u8 *data, uz n) {
 u8 *message= malloc(n + 1);
 *message= op;
 memcpy(message + 1, data, n);
 wsput(v->ws, 2, message, n + 1);
 free(message);
}
static void openudp(vconn *v, jval *d, i64 now) {
 const char *ip= jstrv(jget(d, "ip"));
 v->to= (struct sock4){.family= af4, .port= htons((u16)juintv(jget(d, "port")))};
 v->ssrc= (u32)juintv(jget(d, "ssrc"));
 v->udp= dup(v->line->udp);
 pton(af4, ip, &v->to.addr);
 vwatch(v->udp, EPOLLIN, v);
 v->probing= true;
 v->nextprobe= now;
}
static void unwatch(vconn *v) {
 vwatch(v->udp, 0, v);
 close(v->udp);
 v->probing= false;
}
static void discover(vconn *v, i64 now) {
 vline *l= v->line;
 u8 p[74];
 struct sock4 from;
 while(recvfrom(l->udp, p, sizeof(p), dontwait, &from, &(slen){sizeof(from)}) > 0)
  for(uz i= 1; i <= l->seats; ++i) {
   vconn *to= l->live[i].v;
   if(!to->probing || to->ssrc != readbe32(p + 4) || memcmp(&to->to, &from, 8)) continue;
   unwatch(to);
   to->nextprobe= i64max;
   to->nextping= now + 5 * second;
   say(to, "{\"op\":1,\"d\":{\"protocol\":\"udp\",\"data\":{\"address\":\"%.64s\",\"port\":%u,\"mode\":\"aead_aes256_gcm_rtpsize\"}}}", (const char *)p + 8,
       (unsigned)readbe16(p + 72));
   wsflush(to->ws);
  }
 if(now < v->nextprobe) return;
 u8 ask[74]= {0, 1, 0, 70};
 writebe32(ask + 4, v->ssrc);
 sendto(l->udp, ask, sizeof(ask), 0, &v->to, sizeof(v->to));
 v->nextprobe= now + second / 2;
}
static void usekey(vconn *v, jval *d) {
 u8 key[32]= {};
 uz i, n;
 jval *item;
 jarreach(jget(d, "secret_key"), i, n, item) key[i]= (u8)juintv(item);
 aeadinit(&v->aead, key, 32, 16);
 v->keyed= true;
 davesess(v->dave, (u16)juintv(jget(d, "dave_protocol_version")));
}
static void onjson(vconn *v, strview text, i64 now) {
 jdoc *doc= jparse(text);
 defer jfree(doc);
 jval *root= jroot(doc), *d= jget(root, "d"), *seq= jget(root, "seq");
 const int id= jinti(jget(d, "transition_id"));
 const u16 version= (u16)juintv(jget(d, "protocol_version"));
 if(seq) v->seq= jinti(seq);
 switch(jinti(jget(root, "op"))) {
 case 2: openudp(v, d, now); break;
 case 4: usekey(v, d); break;
 case 6:
  v->pingms= now / 1'000'000 - jintv(jget(d, "t"));
  v->beats= 0;
  ++v->rev;
  break;
 case 8:
  v->beatns= (i64)(jnum(jget(d, "heartbeat_interval")) * 1e6);
  v->nextbeat= now;
  break;
 case 12:
  if(v->speaking) gwspeak(v, true);
  break;
 case 21: daveprep(v->dave, id, version); break;
 case 22: daverun(v->dave, id); break;
 case 24:
  if(jinti(jget(d, "epoch")) == 1) davesess(v->dave, version);
 }
}
static void onmessage(vconn *v, u8 opcode, strview data, i64 now) {
 if(opcode == 1) onjson(v, data, now);
 else {
  const u8 *p= (const u8 *)data.data;
  v->seq= readbe16(p);
  daveread(v->dave, p[2], p + 3, data.size - 3);
 }
 const bool waiting= v->keyed && !daveready(v->dave);
 if(v->keyed && !v->fault && (!v->ready || waiting != v->awaiting)) {
  v->ready= true;
  v->awaiting= waiting;
  v->closecode= 0;
  v->why= nullptr;
  v->giveup= i64max;
  ++v->rev;
 }
}
static void dial(vconn *v, i64 now) {
 weburl url;
 urlparse(textfrom(v->url), &url);
 v->nexttry= i64max;
 v->closecode= 0;
 v->giveup= now + 5 * second;
 v->dial= dialstart(&url, v->giveup / 1'000'000, true);
 vwatch(dialfd(v->dial), EPOLLIN, v);
}
static webconn *hang(vconn *v) {
 webdial *d= v->dial;
 v->dial= nullptr;
 if(!d) return nullptr;
 vwatch(dialfd(d), 0, v);
 return dialtake(d);
}
static void greet(vconn *v) {
 webconn *c= hang(v);
 v->ws= c ? wsopen(c) : nullptr;
 v->dave= davenew(v->user, v->channel, v);
 if(!v->ws) {
  v->fault= "gateway connection";
  return;
 }
 v->ws->in= realloc(v->ws->in, v->ws->len);
 v->ws->incap= v->ws->len;
 vwatch(v->ws->stream->fd, EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLET, v);
 wsput(v->ws, 1, v->identify, strlen(v->identify));
}
void gwstep(vconn *v, i64 now) {
 if(now >= v->nexttry) dial(v, now);
 if(v->dial && v->io) greet(v);
 while(v->ws && v->io && !v->fault) {
  u8 opcode;
  strview data;
  const webrc r= wsread(v->ws, &opcode, &data);
  if(r == wcmessage) onmessage(v, opcode, data, now);
  else if(r == wcreading) v->io= false;
  else if(r != wcpong) {
   if(r == wcclose && data.size >= 2) v->closecode= readbe16((const u8 *)data.data);
   v->dead= vdead(v->closecode);
   v->rev+= v->dead;
   v->fault= "gateway connection";
  }
 }
 if(now >= v->giveup) v->fault= v->probing ? "udp discovery" : "handshake timeout";
 if(now >= v->nextbeat) {
  if(v->beats == 2) v->fault= "heartbeat timeout";
  ++v->beats;
  v->nextbeat= now + v->beatns;
  say(v, "{\"op\":3,\"d\":{\"t\":%ld,\"seq_ack\":%d}}", now / 1'000'000, v->seq);
 }
 if(v->probing) discover(v, now);
 if(now >= v->nextping) {
  v->attempts= 0;
  u32 count[2]= {v->pings++};
  sendto(v->line->udp, count, sizeof(count), 0, &v->to, sizeof(v->to));
  v->nextping= now + 5 * second;
 }
}
void gwclose(vconn *v) {
 httpfree(hang(v));
 if(v->ws) wsflush(v->ws);
 wsfree(v->ws);
 v->ws= nullptr;
 davefree(v->dave);
 v->dave= nullptr;
 if(v->probing) unwatch(v);
 stutzero(v);
 v->rev+= v->ready;
 v->io= v->ready= v->awaiting= v->keyed= v->speaking= false;
 v->nexttry= v->giveup= v->nextbeat= v->nextprobe= v->nextping= i64max;
 v->nextframe= v->slot= v->lastpkt= v->rtpclock= 0;
 v->silence= 0;
 v->beats= 0;
 v->seq= -1;
 v->pingms= -1;
}
