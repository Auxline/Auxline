// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "context.h"
#include "mls.h"
#include <openssl/aead.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
 EVP_AEAD_CTX *aead;
 uint8_t secret[32];
 uint32_t next;
} sender;
struct davectx {
 struct voiceconn *voice;
 mlskeys me;
 mlsgroup *group, *pending;
 mlsprop *queue;
 sender audio, next;
 int transition;
 uint16_t version, coming;
};
static void ratchet(sender *s) {
 uint8_t key[16], round[4];
 writebe32(round, s->next >> 24);
 mlsexpand(key, 16, s->secret, "key", (CBS){round, 4});
 mlsexpand(s->secret, 32, s->secret, "secret", (CBS){round, 4});
 EVP_AEAD_CTX_free(s->aead);
 s->aead = EVP_AEAD_CTX_new(EVP_aead_aes_128_gcm(), key, 16, 8);
}
static void swap(sender *to, sender with) {
 EVP_AEAD_CTX_free(to->aead);
 *to = with;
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
 if(c) *c = (davectx){.voice = v, .me = {.user = user, .channel = channel}};
 return c;
}
bool daveready(const davectx *c) { return !c->version || c->audio.aead; }
void davesession(davectx *c, uint16_t version) {
 settle(c, nullptr);
 swap(&c->audio, (sender){});
 swap(&c->next, (sender){});
 mlsdrop(&c->me);
 c->version = c->coming = version;
 if(!version) return;
 freshkeys(&c->me);
 davesend(c->voice, 26, CBB_data(&c->me.package), CBB_len(&c->me.package));
}
void davefree(davectx *c) {
 if(!c) return;
 davesession(c, 0);
 CBB_cleanup(&c->me.ext);
 free(c);
}
void daveexecute(davectx *c, int id) {
 if(id != c->transition) return;
 if(!c->coming) davesession(c, 0);
 if(!c->next.aead) return;
 swap(&c->audio, c->next);
 c->next = (sender){};
}
void daveprepare(davectx *c, int id, uint16_t version) {
 c->transition = id;
 c->coming = version;
 if(id) davereply(c->voice, 23, id);
 else daveexecute(c, id);
}
static void propose(davectx *c, CBS in) {
 if(!c->group) c->group = mlsstart(&c->me);
 if(!c->group) return;
 mlspropose(&c->queue, c->group->epoch, in);
 mlsfree(c->pending);
 c->pending = nullptr;
 if(!c->queue) return;
 CBB out;
 CBB_init(&out, 1024);
 c->pending = mlscommit(&c->me, c->group, c->queue, &out);
 davesend(c->voice, 28, CBB_data(&out), CBB_len(&out));
 CBB_cleanup(&out);
}
void daveread(davectx *c, uint8_t op, const uint8_t *data, size_t n) {
 CBS in = {data, n};
 uint16_t id = 0;
 if(op == 25) mlssender(&c->me, in);
 if(!c->me.sign) return;
 if(op == 27) propose(c, in);
 if(op != 30 && (op != 29 || !c->group)) return;
 CBS_get_u16(&in, &id);
 mlsgroup *group = op == 30                                                                           ? mlsjoin(&c->me, in)
                   : c->pending && in.len > 66 && !memcmp(in.data + in.len - 66, c->pending->tag, 33) ? c->pending
                                                                                                      : mlsapply(&c->me, c->group, c->queue, in);
 if(!group) {
  davereply(c->voice, 31, id);
  davesession(c, 1);
  return;
 }
 if(EVP_HPKE_KEY_kem(&group->leaf)) EVP_HPKE_KEY_move(&c->me.leaf, &group->leaf);
 settle(c, group);
 swap(&c->next, (sender){.next = 1});
 memcpy(c->next.secret, group->media, 32);
 ratchet(&c->next);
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
 size_t len = 0;
 EVP_AEAD_CTX_seal(c->audio.aead, out, &len, n + 8, nonce, 12, opus, n, nullptr, 0);
 for(; t > 127; t >>= 7) out[len++] = (uint8_t)(t | 128);
 out[len++] = (uint8_t)t;
 out[len] = (uint8_t)(len - n + 3);
 out[++len] = 250;
 out[++len] = 250;
 return len + 1;
}
