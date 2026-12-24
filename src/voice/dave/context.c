// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "context.h"
#include "mls.h"
#include <stdlib.h>
#include <string.h>
typedef struct {
 aead aead;
 bool ready;
 uint8_t secret[32];
 uint32_t next;
} sender;
struct davectx {
 struct voiceconn *voice;
 mlskeys me;
 mlsgroup *group, *pending;
 mlsprop *queue;
 sender audio;
 uint8_t next[32];
 bool fresh;
 int transition;
 uint16_t version, coming;
};
static void ratchet(sender *s) {
 uint8_t key[16], round[4];
 writebe32(round, s->next >> 24);
 mlsexpand(key, 16, s->secret, "key", (bin){round, 4});
 mlsexpand(s->secret, 32, s->secret, "secret", (bin){round, 4});
 aeadinit(&s->aead, aesgcm, key, 8);
 s->ready = true;
}
static void settle(davectx *c, mlsgroup *group) {
 if(c->pending != group) mlsfree(c->pending);
 mlsfree(c->group);
 c->pending = nullptr;
 c->group = group;
 while(c->queue) {
  mlsprop *p = c->queue;
  c->queue = p->next;
  free(p);
 }
}
davectx *davenew(uint64_t user, uint64_t channel, struct voiceconn *v) {
 davectx *c = malloc(sizeof(*c));
 *c = (davectx){.voice = v, .me = {.user = user, .channel = channel}};
 return c;
}
bool daveready(const davectx *c) { return !c->version || c->audio.ready; }
void davesession(davectx *c, uint16_t version) {
 settle(c, nullptr);
 c->audio = (sender){};
 c->fresh = false;
 mlsdrop(&c->me);
 c->version = c->coming = version;
 if(!version) return;
 freshkeys(&c->me);
 davesend(c->voice, 26, c->me.package.buf, c->me.package.len);
}
void davefree(davectx *c) {
 if(!c) return;
 davesession(c, 0);
 free(c->me.ext.buf);
 free(c);
}
void daveexecute(davectx *c, int id) {
 if(id != c->transition) return;
 if(!c->coming) davesession(c, 0);
 if(!c->fresh) return;
 c->fresh = false;
 c->audio.next = 1;
 memcpy(c->audio.secret, c->next, 32);
 ratchet(&c->audio);
}
void daveprepare(davectx *c, int id, uint16_t version) {
 c->transition = id;
 c->coming = version;
 if(id) davereply(c->voice, 23, id);
 else daveexecute(c, id);
}
static void propose(davectx *c, bin in) {
 if(!c->group) c->group = mlsstart(&c->me);
 mlspropose(&c->queue, c->group->epoch, in);
 mlsfree(c->pending);
 c->pending = nullptr;
 if(!c->queue) return;
 blob out = {};
 c->pending = mlscommit(&c->me, c->group, c->queue, &out);
 davesend(c->voice, 28, out.buf, out.len);
 free(out.buf);
}
void daveread(davectx *c, uint8_t op, const uint8_t *data, size_t n) {
 bin in = {data, n};
 if(op == 25) mlssender(&c->me, in);
 if(!c->me.sign.set) return;
 if(op == 27) propose(c, in);
 if(op != 30 && (op != 29 || !c->group)) return;
 const uint16_t id = readbe16(data);
 in = (bin){data + 2, n - 2};
 mlsgroup *group = c->pending;
 if(op == 30) group = mlsjoin(&c->me, in);
 else if(!group || in.len <= 66 || memcmp(in.data + in.len - 66, group->tag, 33)) group = mlsapply(&c->me, c->group, c->queue, in);
 if(!group) {
  davereply(c->voice, 31, id);
  davesession(c, 1);
  return;
 }
 if(group->leaf.set) c->me.leaf = group->leaf;
 settle(c, group);
 c->fresh = true;
 memcpy(c->next, group->media, 32);
 daveprepare(c, id, 1);
}
size_t daveseal(davectx *c, const uint8_t *opus, size_t n, uint8_t *out) {
 if(!c->version) {
  memcpy(out, opus, n);
  return n;
 }
 uint32_t t = c->audio.next;
 if(!(t & 0xffffff)) ratchet(&c->audio);
 ++c->audio.next;
 uint8_t nonce[12] = {};
 memcpy(nonce + 8, &t, 4);
 size_t len = aeadseal(&c->audio.aead, out, nonce, opus, n, nullptr, 0);
 for(; t > 127; t >>= 7) out[len++] = (uint8_t)(t | 128);
 out[len++] = (uint8_t)t;
 out[len] = (uint8_t)(len - n + 3);
 out[++len] = 250;
 out[++len] = 250;
 return len + 1;
}
