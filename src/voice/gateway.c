// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "link.h"
#include <arpa/inet.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stddefer.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <yyjson.h>
static constexpr int64_t second = 1'000'000'000;
bool voicedead(uint16_t code) { return code == 4004 || code == 4006 || code == 4014 || code == 4021 || code == 4022; }
const char *voicewhy(uint16_t code) {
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
[[gnu::format(printf, 2, 3)]] static void say(voiceconn *v, const char *format, ...) {
 char text[256];
 va_list args;
 va_start(args, format);
 const int n = vsnprintf(text, sizeof(text), format, args);
 va_end(args);
 wsput(v->ws, 1, text, (size_t)n);
}
void gwspeak(voiceconn *v, bool on) {
 v->speaking = on;
 say(v, "{\"op\":5,\"d\":{\"speaking\":%d,\"delay\":0,\"ssrc\":%" PRIu32 "}}", on, v->ssrc);
 wsflush(v->ws);
}
void davereply(voiceconn *v, int op, int id) { say(v, "{\"op\":%d,\"d\":{\"transition_id\":%d}}", op, id); }
void davesend(voiceconn *v, uint8_t op, const uint8_t *data, size_t n) {
 uint8_t *message = malloc(n + 1);
 if(!message) return;
 *message = op;
 memcpy(message + 1, data, n);
 wsput(v->ws, 2, message, n + 1);
 free(message);
}
static void openudp(voiceconn *v, yyjson_val *d, int64_t now) {
 size_t i, n;
 yyjson_val *mode;
 v->xchacha = true;
 yyjson_arr_foreach(yyjson_obj_get(d, "modes"), i, n, mode)
  if(yyjson_equals_str(mode, "aead_aes256_gcm_rtpsize")) v->xchacha = false;
 const char *ip = yyjson_get_str(yyjson_obj_get(d, "ip"));
 struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons((uint16_t)yyjson_get_uint(yyjson_obj_get(d, "port")))};
 v->ssrc = (uint32_t)yyjson_get_uint(yyjson_obj_get(d, "ssrc"));
 v->udp = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
 setsockopt(v->udp, SOL_SOCKET, SO_RCVBUF, &(int){0}, sizeof(int));
 inet_pton(AF_INET, ip, &to.sin_addr);
 if(connect(v->udp, (const struct sockaddr *)&to, sizeof(to))) {
  v->fault = "udp transport";
  return;
 }
 voicewatch(v->udp, EPOLLIN, v);
 v->probing = true;
 v->nextprobe = now;
 v->giveup = now + 15 * second;
}
static void discover(voiceconn *v, int64_t now) {
 uint8_t p[74] = {};
 if((size_t)recv(v->udp, p, sizeof(p), 0) == sizeof(p) && p[1] == 2) {
  voicewatch(v->udp, 0, v);
  v->probing = false;
  v->nextprobe = INT64_MAX;
  v->nextping = now + 5 * second;
  v->giveup = now + 15 * second;
  say(v, "{\"op\":1,\"d\":{\"protocol\":\"udp\",\"data\":{\"address\":\"%.64s\",\"port\":%u,\"mode\":\"%s\"}}}", (const char *)p + 8, (unsigned)readbe16(p + 72),
      v->xchacha ? "aead_xchacha20_poly1305_rtpsize" : "aead_aes256_gcm_rtpsize");
 } else if(now >= v->nextprobe) {
  uint8_t ask[74] = {0, 1, 0, 70};
  writebe32(ask + 4, v->ssrc);
  send(v->udp, ask, sizeof(ask), 0);
  v->nextprobe = now + second / 2;
 }
}
static void usekey(voiceconn *v, yyjson_val *d) {
 uint8_t key[32] = {};
 size_t i, n;
 yyjson_val *item;
 yyjson_arr_foreach(yyjson_obj_get(d, "secret_key"), i, n, item)
  if(i < sizeof(key)) key[i] = (uint8_t)yyjson_get_uint(item);
 EVP_AEAD_CTX_cleanup(&v->aead);
 if(!EVP_AEAD_CTX_init(&v->aead, v->xchacha ? EVP_aead_xchacha20_poly1305() : EVP_aead_aes_256_gcm(), key, sizeof(key), 16, nullptr)) {
  v->fault = "encryption error";
  return;
 }
 v->keyed = true;
 davesession(v->dave, (uint16_t)yyjson_get_uint(yyjson_obj_get(d, "dave_protocol_version")));
}
static void onjson(voiceconn *v, strview text, int64_t now) {
 yyjson_doc *doc = yyjson_read(text.data, text.size, 0);
 defer yyjson_doc_free(doc);
 yyjson_val *root = yyjson_doc_get_root(doc), *d = yyjson_obj_get(root, "d"), *seq = yyjson_obj_get(root, "seq");
 const int id = yyjson_get_int(yyjson_obj_get(d, "transition_id"));
 const uint16_t version = (uint16_t)yyjson_get_uint(yyjson_obj_get(d, "protocol_version"));
 if(seq) v->seq = yyjson_get_int(seq);
 switch(yyjson_get_int(yyjson_obj_get(root, "op"))) {
 case 2: openudp(v, d, now); break;
 case 4: usekey(v, d); break;
 case 6:
  v->ping_ms = now / 1'000'000 - yyjson_get_sint(yyjson_obj_get(d, "t"));
  v->beats = 0;
  ++v->rev;
  break;
 case 8:
  v->beat_ns = (int64_t)(yyjson_get_num(yyjson_obj_get(d, "heartbeat_interval")) * 1e6);
  v->nextbeat = now;
  break;
 case 12:
  if(v->speaking) gwspeak(v, true);
  break;
 case 21: daveprepare(v->dave, id, version); break;
 case 22: daveexecute(v->dave, id); break;
 case 24:
  if(yyjson_get_int(yyjson_obj_get(d, "epoch")) == 1) davesession(v->dave, version);
 }
}
static void onmessage(voiceconn *v, uint8_t opcode, strview data, int64_t now) {
 if(opcode == 1) onjson(v, data, now);
 else if(data.size >= 3) {
  const uint8_t *p = (const uint8_t *)data.data;
  v->seq = readbe16(p);
  daveread(v->dave, p[2], p + 3, data.size - 3);
 }
 const bool waiting = v->keyed && !daveready(v->dave);
 if(v->keyed && !v->fault && (!v->ready || waiting != v->awaiting)) {
  v->ready = true;
  v->awaiting = waiting;
  v->attempts = 0;
  v->closecode = 0;
  v->why = nullptr;
  v->giveup = INT64_MAX;
  ++v->rev;
 }
}
static void dial(voiceconn *v, int64_t now) {
 weburl url;
 urlparse(textfrom(v->url), &url);
 v->nexttry = INT64_MAX;
 v->closecode = 0;
 v->giveup = now + 30 * second;
 v->dial = dialstart(&url, mono_ms() + 30'000, true);
 if(v->dial) voicewatch(dialfd(v->dial), EPOLLIN, v);
 else v->fault = "voice setup failed";
}
static webconn *hang(voiceconn *v) {
 webdial *d = v->dial;
 v->dial = nullptr;
 if(!d) return nullptr;
 voicewatch(dialfd(d), 0, v);
 return dialtake(d);
}
static void greet(voiceconn *v) {
 webconn *c = hang(v);
 v->ws = c ? wsopen(c) : nullptr;
 v->dave = davenew(v->user, v->channel, v);
 if(!v->ws || !v->dave) {
  v->fault = "gateway connection";
  return;
 }
 uint8_t *in = realloc(v->ws->in, v->ws->len);
 if(in) {
  v->ws->in = in;
  v->ws->incap = v->ws->len;
 }
 voicewatch(v->ws->stream->fd, EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLET, v);
 wsput(v->ws, 1, v->identify, strlen(v->identify));
}
void gwstep(voiceconn *v, int64_t now) {
 if(now >= v->nexttry) dial(v, now);
 if(v->dial && v->io) greet(v);
 while(v->ws && v->io && !v->fault) {
  uint8_t opcode;
  strview data;
  const webrc r = wsread(v->ws, &opcode, &data);
  if(r == wcmessage) onmessage(v, opcode, data, now);
  else if(r == wcreading || r == wcwriting) v->io = false;
  else if(r != wcpong) {
   if(r == wcclose && data.size >= 2) v->closecode = readbe16((const uint8_t *)data.data);
   v->dead = voicedead(v->closecode);
   v->rev += v->dead;
   v->fault = "gateway connection";
  }
 }
 if(now >= v->giveup) v->fault = v->probing ? "udp discovery" : "handshake timeout";
 if(now >= v->nextbeat) {
  if(v->beats == 2) v->fault = "heartbeat timeout";
  ++v->beats;
  v->nextbeat = now + v->beat_ns;
  say(v, "{\"op\":3,\"d\":{\"t\":%" PRId64 ",\"seq_ack\":%d}}", now / 1'000'000, v->seq);
 }
 if(v->probing) discover(v, now);
 if(now >= v->nextping) {
  uint32_t count[2] = {v->pings++};
  send(v->udp, count, sizeof(count), 0);
  v->nextping = now + 5 * second;
 }
}
void gwclose(voiceconn *v) {
 httpfree(hang(v));
 if(v->ws) wsflush(v->ws);
 wsfree(v->ws);
 v->ws = nullptr;
 davefree(v->dave);
 v->dave = nullptr;
 if(v->udp >= 0) close(v->udp);
 v->udp = -1;
 EVP_AEAD_CTX_cleanup(&v->aead);
 stutterzero(v);
 v->rev += v->ready;
 v->io = v->ready = v->awaiting = v->probing = v->keyed = v->speaking = false;
 v->nexttry = v->giveup = v->nextbeat = v->nextprobe = v->nextping = INT64_MAX;
 v->nextframe = v->slot = v->lastpacket = v->rtpclock = 0;
 v->silence = 0;
 v->beats = 0;
 v->seq = -1;
 v->ping_ms = -1;
}
