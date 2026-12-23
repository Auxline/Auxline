// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "mls.h"
#include <openssl/aead.h>
#include <openssl/digest.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/hkdf.h>
#include <openssl/hmac.h>
#include <openssl/nid.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <stddefer.h>
#include <stdlib.h>
#include <string.h>
enum { leafcap = 128, nodecap = 2 * leafcap - 1 };
typedef struct {
 size_t node, kid;
 CBS pub;
 uint8_t key[65], wire[101], hash[32];
} step;
static const bool nobody[leafcap];
static CBS view(const CBB *b) { return (CBS){CBB_data(b), CBB_len(b)}; }
static CBS get(CBS *in) {
 CBS out = {};
 uint8_t b = 0;
 CBS_get_u8(in, &b);
 uint32_t n = b & 63;
 for(unsigned left = (1U << (b >> 6)) - 1; left && CBS_get_u8(in, &b); --left) n = n << 8 | b;
 CBS_get_bytes(in, &out, n);
 return out;
}
static size_t head(size_t n) { return n < 64 ? 1 : n < 16384 ? 2 : 4; }
static void size(CBB *out, size_t n) {
 if(n < 64) CBB_add_u8(out, (uint8_t)n);
 else if(n < 16384) CBB_add_u16(out, (uint16_t)(n | 0x4000));
 else CBB_add_u32(out, (uint32_t)n | 0x80000000);
}
static void add(CBB *out, CBS v) { CBB_add_bytes(out, v.data, v.len); }
static void put(CBB *out, CBS v) {
 size(out, v.len);
 add(out, v);
}
static void labeled(CBB *out, const char *label, CBS text) {
 const size_t n = strlen(label);
 size(out, n + 8);
 CBB_add_bytes(out, (const uint8_t *)"MLS 1.0 ", 8);
 CBB_add_bytes(out, (const uint8_t *)label, n);
 put(out, text);
}
static void hash(uint8_t out[32], CBS a, CBS b) {
 SHA256_CTX sha;
 SHA256_Init(&sha);
 SHA256_Update(&sha, a.data, a.len);
 SHA256_Update(&sha, b.data, b.len);
 SHA256_Final(out, &sha);
}
static void ref(uint8_t out[32], const char *label, CBS text) {
 CBB b;
 CBB_init(&b, text.len + 64);
 labeled(&b, label, text);
 hash(out, view(&b), (CBS){});
 CBB_cleanup(&b);
}
static void sign(CBB *out, const mlskeys *me, const char *label, size_t at, CBS tail) {
 uint8_t sum[32], sig[80];
 unsigned n = 0;
 add(out, tail);
 ref(sum, label, (CBS){CBB_data(out) + at, CBB_len(out) - at});
 CBB_discard(out, tail.len);
 ECDSA_sign(0, sum, 32, sig, &n, me->sign);
 put(out, (CBS){sig, n});
}
static void mac(uint8_t out[32], const uint8_t key[32], CBS text) {
 unsigned n;
 HMAC(EVP_sha256(), key, 32, text.data, text.len, out, &n);
}
void mlsexpand(uint8_t *out, size_t n, const uint8_t secret[32], const char *label, CBS ctx) {
 CBB info;
 CBB_init(&info, 256);
 CBB_add_u16(&info, (uint16_t)n);
 labeled(&info, label, ctx);
 HKDF_expand(out, n, EVP_sha256(), secret, 32, CBB_data(&info), CBB_len(&info));
 CBB_cleanup(&info);
}
static void next(uint8_t out[32], const uint8_t secret[32], const char *label) { mlsexpand(out, 32, secret, label, (CBS){}); }
static void nodekey(EVP_HPKE_KEY *key, const uint8_t secret[32]) {
 uint8_t node[32];
 next(node, secret, "node");
 EVP_HPKE_KEY_derive(key, EVP_hpke_p256_hkdf_sha256(), node, 32);
}
static CBS pub(const EVP_HPKE_KEY *key, uint8_t out[65]) {
 size_t n = 0;
 EVP_HPKE_KEY_public_key(key, out, &n, 65);
 return (CBS){out, n};
}
static void seal(CBB *out, CBS to, const char *label, CBS ctx, CBS text) {
 uint8_t enc[65], box[84];
 size_t encn = 0, n = 0;
 EVP_HPKE_CTX hpke = {};
 CBB info;
 CBB_init(&info, ctx.len + 64);
 labeled(&info, label, ctx);
 if(EVP_HPKE_CTX_setup_sender(&hpke, enc, &encn, sizeof(enc), EVP_hpke_p256_hkdf_sha256(), EVP_hpke_hkdf_sha256(), EVP_hpke_aes_128_gcm(), to.data, to.len, CBB_data(&info),
                              CBB_len(&info)))
  EVP_HPKE_CTX_seal(&hpke, box, &n, sizeof(box), text.data, text.len, nullptr, 0);
 put(out, (CBS){enc, encn});
 put(out, (CBS){box, n});
 EVP_HPKE_CTX_cleanup(&hpke);
 CBB_cleanup(&info);
}
static size_t unseal(uint8_t *out, size_t cap, const EVP_HPKE_KEY *key, const char *label, CBS ctx, CBS enc, CBS box) {
 size_t n = 0;
 EVP_HPKE_CTX hpke = {};
 CBB info;
 CBB_init(&info, ctx.len + 64);
 labeled(&info, label, ctx);
 if(EVP_HPKE_CTX_setup_recipient(&hpke, key, EVP_hpke_hkdf_sha256(), EVP_hpke_aes_128_gcm(), enc.data, enc.len, CBB_data(&info), CBB_len(&info)))
  EVP_HPKE_CTX_open(&hpke, out, &n, cap, box.data, box.len, nullptr, 0);
 EVP_HPKE_CTX_cleanup(&hpke);
 CBB_cleanup(&info);
 return n;
}
static void aead(CBB *out, const uint8_t joiner[32], CBS in, typeof(EVP_AEAD_CTX_seal) *run) {
 uint8_t secret[32], key[16], nonce[12], *to;
 size_t n = 0;
 const size_t cap = in.len + 16;
 mac(secret, joiner, (CBS){(const uint8_t[32]){}, 32});
 next(secret, secret, "welcome");
 mlsexpand(key, 16, secret, "key", (CBS){});
 mlsexpand(nonce, 12, secret, "nonce", (CBS){});
 EVP_AEAD_CTX *ctx = EVP_AEAD_CTX_new(EVP_aead_aes_128_gcm(), key, 16, 16);
 CBB_reserve(out, &to, cap);
 run(ctx, to, &n, cap, nonce, 12, in.data, in.len, nullptr, 0);
 CBB_did_write(out, n);
 EVP_AEAD_CTX_free(ctx);
}
static unsigned level(size_t i) {
 unsigned n = 0;
 while(i >> n & 1) ++n;
 return n;
}
static size_t span(size_t i) { return (size_t)1 << level(i); }
static size_t up(size_t i) {
 const size_t s = span(i);
 return i & 2 * s ? i - s : i + s;
}
static bool below(size_t i, size_t node) { return i + span(node) > node && i < node + span(node); }
static size_t meet(size_t a, size_t b) {
 do a = up(a);
 while(!below(b, a));
 return a;
}
static CBS leaf(CBS *in) {
 CBS out = *in;
 uint8_t source = 0;
 get(in);
 get(in);
 CBS_skip(in, 2);
 for(int i = 0; i < 6; ++i) get(in);
 CBS_get_u8(in, &source);
 if(source == 1) CBS_skip(in, 16);
 if(source == 3) get(in);
 get(in);
 get(in);
 out.len -= in->len;
 return out;
}
static CBS packed(CBS package) {
 CBS_skip(&package, 4);
 get(&package);
 return leaf(&package);
}
static size_t readtree(CBS in, CBS nodes[nodecap]) {
 size_t n = 0;
 memset(nodes, 0, nodecap * sizeof(*nodes));
 for(uint8_t has; n < nodecap && CBS_get_u8(&in, &has); ++n) {
  if(!has) continue;
  CBS_skip(&in, 1);
  nodes[n] = in;
  if(n & 1) {
   get(&in);
   get(&in);
   get(&in);
  } else leaf(&in);
  nodes[n].len -= in.len;
 }
 return n;
}
static void writetree(CBB *out, const CBS *nodes, size_t count, const bool *joins) {
 for(size_t i = 0; i < count; ++i) {
  CBS node = nodes[i];
  CBB_add_u8(out, node.len != 0);
  if(!node.len) continue;
  CBB_add_u8(out, i & 1 ? 2 : 1);
  if(!(i & 1)) {
   add(out, node);
   continue;
  }
  put(out, get(&node));
  put(out, get(&node));
  CBS old = get(&node);
  bool late[leafcap] = {};
  uint8_t list[4 * leafcap];
  size_t n = 0;
  for(uint32_t l; CBS_get_u32(&old, &l);)
   if(l < leafcap) late[l] = true;
  for(uint32_t l = 0; l < leafcap; ++l) {
   if(!late[l] && (!joins[l] || !below(2 * l, i))) continue;
   writebe32(list + n, l);
   n += 4;
  }
  put(out, (CBS){list, n});
 }
}
static void treehash(const CBS *nodes, size_t i, uint8_t out[32]) {
 const size_t half = span(i) / 2;
 const uint8_t top[] = {half ? 2 : 1, 0, 0, 0, (uint8_t)(i / 2), nodes[i].len != 0};
 uint8_t kids[66] = {32};
 SHA256_CTX sha;
 SHA256_Init(&sha);
 SHA256_Update(&sha, top, half ? 1 : 5);
 SHA256_Update(&sha, top + 5, 1);
 SHA256_Update(&sha, nodes[i].data, nodes[i].len);
 if(half) {
  treehash(nodes, i - half, kids + 1);
  treehash(nodes, i + half, kids + 34);
  kids[33] = 32;
  SHA256_Update(&sha, kids, sizeof(kids));
 }
 SHA256_Final(out, &sha);
}
static size_t resolve(const CBS *nodes, const bool *joins, size_t i, uint8_t to[nodecap], size_t n) {
 const size_t half = span(i) / 2;
 CBS node = nodes[i];
 if(!node.len) return half ? resolve(nodes, joins, i + half, to, resolve(nodes, joins, i - half, to, n)) : n;
 if(n < nodecap && (half || !joins[i / 2])) to[n++] = (uint8_t)i;
 if(!half) return n;
 get(&node);
 get(&node);
 CBS late = get(&node);
 for(uint32_t l; n < nodecap && CBS_get_u32(&late, &l);)
  if(l < leafcap && !joins[l]) to[n++] = (uint8_t)(2 * l);
 return n;
}
static size_t climb(CBS *nodes, size_t from, step *steps) {
 uint8_t to[nodecap];
 size_t n = 0;
 for(size_t i = from, node; (node = up(i)) < nodecap; i = node) {
  const size_t kid = 2 * node - i;
  nodes[node] = (CBS){};
  if(steps && resolve(nodes, nobody, kid, to, 0)) steps[n++] = (step){.node = node, .kid = kid};
 }
 return n;
}
static void setparents(CBS *nodes, step *steps, size_t n) {
 CBS above = {};
 while(n) {
  step *s = &steps[--n];
  uint8_t kid[33] = {32};
  CBB wire;
  CBB_init_fixed(&wire, s->wire, sizeof(s->wire));
  put(&wire, s->pub);
  put(&wire, above);
  treehash(nodes, s->kid, kid + 1);
  hash(s->hash, view(&wire), (CBS){kid, 33});
  CBB_add_u8(&wire, 0);
  nodes[s->node] = view(&wire);
  above = (CBS){s->hash, 32};
 }
}
static mlsprop *find(mlsprop *queue, CBS *refs) {
 CBS_skip(refs, 1);
 const CBS id = get(refs);
 while(queue && !CBS_mem_equal(&id, queue->ref, 32)) queue = queue->next;
 return queue;
}
static size_t change(mlsprop *queue, CBS refs, CBS nodes[nodecap], const mlsgroup *now, bool joins[leafcap], CBB *tree) {
 size_t count = readtree(view(&now->tree), nodes);
 for(CBS left = refs; left.len;) {
  const mlsprop *p = find(queue, &left);
  if(!p || p->package.len || p->leaf >= leafcap) continue;
  climb(nodes, 2 * p->leaf, nullptr);
  nodes[2 * p->leaf] = (CBS){};
 }
 while(count && !nodes[count - 1].len) --count;
 for(CBS left = refs; left.len;) {
  mlsprop *p = find(queue, &left);
  if(!p || !p->package.len) continue;
  uint32_t at = 0;
  while(at < leafcap && nodes[2 * at].len) ++at;
  if(at == leafcap) break;
  nodes[2 * at] = packed(p->package);
  joins[at] = true;
  p->leaf = at;
  if(2 * at >= count) count = 2 * at + 1;
 }
 writetree(tree, nodes, count, joins);
 return readtree(view(tree), nodes);
}
static CBS confirmed(const mlsgroup *s) { return (CBS){s->confirmed, s->epoch ? 32 : 0}; }
static void context(CBB *out, const mlskeys *me, uint64_t epoch, const uint8_t root[32], CBS transcript) {
 CBB_add_u32(out, 0x10002);
 CBB_add_u8(out, 8);
 CBB_add_u64(out, me->channel);
 CBB_add_u64(out, epoch);
 put(out, (CBS){root, 32});
 put(out, transcript);
 put(out, view(&me->ext));
}
static void settle(mlsgroup *s, const mlskeys *me, const mlsgroup *now, const CBS *nodes, size_t count, uint8_t root[32], CBB *ctx) {
 size_t top = 2;
 while(top <= count) top *= 2;
 writetree(&s->tree, nodes, count, nobody);
 treehash(nodes, top / 2 - 1, root);
 context(ctx, me, s->epoch, root, confirmed(now));
}
static void derive(mlsgroup *s, const mlskeys *me, const uint8_t joiner[32]) {
 uint8_t key[32], epoch[32], user[32];
 mac(key, joiner, (CBS){(const uint8_t[32]){}, 32});
 mlsexpand(epoch, 32, key, "epoch", view(&s->ctx));
 next(s->init, epoch, "init");
 next(s->member, epoch, "membership");
 next(key, epoch, "confirm");
 s->tag[0] = 32;
 mac(s->tag + 1, key, confirmed(s));
 hash(s->interim, confirmed(s), (CBS){s->tag, 33});
 next(key, epoch, "exporter");
 next(key, key, "Discord Secure Frames v0");
 SHA256((const uint8_t *)&me->user, 8, user);
 mlsexpand(s->media, 16, key, "exported", (CBS){user, 32});
}
static void advance(mlsgroup *s, const mlskeys *me, const mlsgroup *now, const uint8_t commit[32], const uint8_t root[32], CBS wire, uint8_t joiner[32]) {
 uint8_t pre[32];
 CBS_skip(&wire, 2);
 hash(s->confirmed, (CBS){now->interim, 32}, wire);
 context(&s->ctx, me, s->epoch, root, confirmed(s));
 mac(pre, now->init, (CBS){commit, 32});
 mlsexpand(joiner, 32, pre, "joiner", view(&s->ctx));
 derive(s, me, joiner);
}
static mlsgroup *fresh(const mlsgroup *now) {
 mlsgroup *s = calloc(1, sizeof(*s));
 if(!s) return nullptr;
 if(now) {
  s->epoch = now->epoch + 1;
  s->self = now->self;
  memcpy(s->path, now->path, sizeof(s->path));
 }
 CBB_init(&s->ctx, 256);
 CBB_init(&s->tree, 1024);
 return s;
}
void mlsfree(mlsgroup *s) {
 if(!s) return;
 CBB_cleanup(&s->ctx);
 CBB_cleanup(&s->tree);
 EVP_HPKE_KEY_cleanup(&s->leaf);
 free(s);
}
static void bufs(CBB *b, size_t n) {
 while(n) CBB_init(&b[--n], 1024);
}
static void drop(CBB *b, size_t n) {
 while(n) CBB_cleanup(&b[--n]);
}
static void leafnode(CBB *out, const mlskeys *me, const EVP_HPKE_KEY *key, CBS source, CBS tail) {
 const size_t at = CBB_len(out);
 uint8_t bytes[65];
 put(out, pub(key, bytes));
 CBB_add_u16(out, 0x4041);
 EC_POINT_point2cbb(out, EC_KEY_get0_group(me->sign), EC_KEY_get0_public_key(me->sign), POINT_CONVERSION_UNCOMPRESSED, nullptr);
 CBB_add_u16(out, 1);
 CBB_add_u8(out, 8);
 CBB_add_u64(out, me->user);
 CBB_add_bytes(out, (const uint8_t[]){2, 0, 1, 2, 0, 2, 0, 0, 2, 0, 1}, 11);
 add(out, source);
 CBB_add_u8(out, 0);
 sign(out, me, "LeafNodeTBS", at, tail);
}
void freshkeys(mlskeys *me) {
 uint8_t bytes[65];
 me->sign = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
 EC_KEY_generate_key(me->sign);
 EVP_HPKE_KEY_generate(&me->leaf, EVP_hpke_p256_hkdf_sha256());
 EVP_HPKE_KEY_generate(&me->init, EVP_hpke_p256_hkdf_sha256());
 CBB_init(&me->package, 512);
 CBB_add_u32(&me->package, 0x10002);
 put(&me->package, pub(&me->init, bytes));
 leafnode(&me->package, me, &me->leaf, (CBS){(const uint8_t[17]){1, [9] = 255, 255, 255, 255, 255, 255, 255, 255}, 17}, (CBS){});
 CBB_add_u8(&me->package, 0);
 sign(&me->package, me, "KeyPackageTBS", 0, (CBS){});
}
void mlsdrop(mlskeys *me) {
 EC_KEY_free(me->sign);
 EVP_HPKE_KEY_cleanup(&me->leaf);
 EVP_HPKE_KEY_cleanup(&me->init);
 CBB_cleanup(&me->package);
 *me = (mlskeys){.user = me->user, .channel = me->channel, .ext = me->ext};
}
void mlssender(mlskeys *me, CBS sender) {
 CBB_cleanup(&me->ext);
 CBB_init(&me->ext, 128);
 CBB_add_u16(&me->ext, 5);
 size(&me->ext, sender.len + head(sender.len));
 put(&me->ext, sender);
}
void mlspropose(mlsprop **queue, uint64_t epoch, CBS in) {
 uint8_t revoke = 0;
 CBS_get_u8(&in, &revoke);
 in = get(&in);
 while(in.len && revoke) {
  const CBS id = get(&in);
  mlsprop **at = queue;
  while(*at && !CBS_mem_equal(&id, (*at)->ref, 32)) at = &(*at)->next;
  mlsprop *old = *at;
  if(old) *at = old->next;
  free(old);
 }
 while(*queue) queue = &(*queue)->next;
 while(in.len) {
  CBS all = in;
  uint64_t when = 0;
  uint32_t target = 0;
  uint16_t kind = 0;
  CBS_skip(&in, 4);
  get(&in);
  CBS_get_u64(&in, &when);
  CBS_skip(&in, 5);
  get(&in);
  CBS_skip(&in, 1);
  CBS_get_u16(&in, &kind);
  CBS package = in;
  if(kind == 1) {
   CBS_skip(&in, 4);
   get(&in);
   leaf(&in);
   get(&in);
   get(&in);
  } else CBS_get_u32(&in, &target);
  package.len = kind == 1 ? package.len - in.len : 0;
  get(&in);
  all.len -= in.len;
  if(when != epoch) continue;
  mlsprop *p = malloc(sizeof(*p) + package.len);
  if(!p) return;
  *p = (mlsprop){.leaf = target, .package = {(const uint8_t *)(p + 1), package.len}};
  memcpy(p + 1, package.data, package.len);
  CBS_skip(&all, 2);
  ref(p->ref, "Proposal Reference", all);
  *queue = p;
  queue = &p->next;
 }
}
mlsgroup *mlsstart(const mlskeys *me) {
 mlsgroup *s = fresh(nullptr);
 if(!s) return nullptr;
 const CBS own = packed(view(&me->package));
 uint8_t root[32], joiner[32];
 writetree(&s->tree, &own, 1, nobody);
 treehash(&own, 0, root);
 context(&s->ctx, me, 0, root, (CBS){});
 RAND_bytes(joiner, 32);
 derive(s, me, joiner);
 return s;
}
static void welcome(CBB *out, const mlskeys *me, const mlsgroup *s, const mlsprop *queue, bool path, const uint8_t joiner[32]) {
 CBB b[3], *info = &b[0], *box = &b[1], *list = &b[2];
 bufs(b, 3);
 defer drop(b, 3);
 const size_t tree = CBB_len(&s->tree), data = tree + head(tree);
 add(info, view(&s->ctx));
 size(info, 2 + head(data) + data);
 CBB_add_u16(info, 2);
 size(info, data);
 put(info, view(&s->tree));
 CBB_add_bytes(info, s->tag, 33);
 CBB_add_u32(info, s->self);
 sign(info, me, "GroupInfoTBS", 0, (CBS){});
 aead(box, joiner, view(info), EVP_AEAD_CTX_seal);
 for(; queue; queue = queue->next) {
  CBS package = queue->package;
  if(!package.len) continue;
  uint8_t id[32], secrets[68] = {32};
  memcpy(secrets + 1, joiner, 32);
  if(path) {
   secrets[33] = 1;
   secrets[34] = 32;
   memcpy(secrets + 35, s->path[level(meet(2 * s->self, 2 * queue->leaf))], 32);
  }
  ref(id, "KeyPackage Reference", package);
  put(list, (CBS){id, 32});
  CBS_skip(&package, 4);
  seal(list, get(&package), "Welcome", view(box), (CBS){secrets, path ? 68 : 35});
 }
 if(!CBB_len(list)) return;
 CBB_add_u16(out, 2);
 put(out, view(list));
 put(out, view(box));
}
mlsgroup *mlscommit(const mlskeys *me, const mlsgroup *now, mlsprop *queue, CBB *out) {
 mlsgroup *s = fresh(now);
 if(!s) return nullptr;
 CBB b[6], *refs = &b[0], *tree = &b[1], *path = &b[2], *list = &b[3], *ctx = &b[4], *auth = &b[5];
 bufs(b, 6);
 defer drop(b, 6);
 CBS nodes[nodecap];
 step steps[7];
 size_t n = 0;
 bool joins[leafcap] = {}, cut = false;
 uint8_t commit[32] = {}, root[32], joiner[32], sum[32], to[nodecap];
 for(const mlsprop *p = queue; p; p = p->next) {
  CBB_add_u16(refs, 0x220);
  CBB_add_bytes(refs, p->ref, 32);
  cut |= !p->package.len;
 }
 const size_t count = change(queue, view(refs), nodes, now, joins, tree);
 if(cut) {
  uint8_t source[34] = {3}, tail[13];
  n = climb(nodes, 2 * s->self, steps);
  RAND_bytes(commit, 32);
  nodekey(&s->leaf, commit);
  for(size_t i = 0; i < n; ++i) {
   EVP_HPKE_KEY key = {};
   next(commit, commit, "path");
   memcpy(s->path[level(steps[i].node)], commit, 32);
   nodekey(&key, commit);
   steps[i].pub = pub(&key, steps[i].key);
   EVP_HPKE_KEY_cleanup(&key);
  }
  next(commit, commit, "path");
  setparents(nodes, steps, n);
  if(n) {
   source[1] = 32;
   memcpy(source + 2, steps[0].hash, 32);
  }
  memcpy(tail, CBB_data(&now->ctx) + 4, 9);
  writebe32(tail + 9, s->self);
  leafnode(path, me, &s->leaf, (CBS){source, n ? 34 : 2}, (CBS){tail, 13});
  nodes[2 * s->self] = view(path);
 }
 settle(s, me, now, nodes, count, root, ctx);
 for(size_t i = 0; i < n; ++i) {
  const size_t left = resolve(nodes, joins, steps[i].kid, to, 0);
  put(list, steps[i].pub);
  size(list, 116 * left);
  for(size_t j = 0; j < left; ++j) {
   CBS node = nodes[to[j]];
   seal(list, get(&node), "UpdatePathNode", view(ctx), (CBS){s->path[level(steps[i].node)], 32});
  }
 }
 if(cut) put(path, view(list));
 CBB_add_u32(out, 0x10001);
 CBB_add_bytes(out, CBB_data(&now->ctx) + 4, 17);
 CBB_add_u8(out, 1);
 CBB_add_u32(out, s->self);
 CBB_add_u16(out, 3);
 put(out, view(refs));
 CBB_add_u8(out, cut);
 add(out, view(path));
 add(auth, view(out));
 add(auth, view(&now->ctx));
 const size_t at = CBB_len(out);
 sign(out, me, "FramedContentTBS", 0, view(&now->ctx));
 advance(s, me, now, commit, root, view(out), joiner);
 CBB_add_bytes(out, s->tag, 33);
 CBB_add_bytes(auth, CBB_data(out) + at, CBB_len(out) - at);
 mac(sum, now->member, view(auth));
 put(out, (CBS){sum, 32});
 welcome(out, me, s, queue, cut, joiner);
 return s;
}
mlsgroup *mlsapply(const mlskeys *me, const mlsgroup *now, mlsprop *queue, CBS in) {
 mlsgroup *s = fresh(now);
 if(!s) return nullptr;
 CBB b[2], *tree = &b[0], *ctx = &b[1];
 bufs(b, 2);
 defer drop(b, 2);
 CBS nodes[nodecap], wire = in, enc = {}, box = {};
 step steps[7];
 size_t n = 0, first = 0, from = 0;
 bool joins[leafcap] = {};
 uint32_t who = 0;
 uint8_t commit[48] = {}, root[32], joiner[32], to[nodecap], path = 0;
 CBS_skip(&in, 4);
 get(&in);
 CBS_skip(&in, 9);
 CBS_get_u32(&in, &who);
 get(&in);
 CBS_skip(&in, 1);
 const size_t count = change(queue, get(&in), nodes, now, joins, tree);
 CBS_get_u8(&in, &path);
 if(path && who < leafcap) {
  const size_t at = meet(2 * s->self, 2 * who);
  n = climb(nodes, 2 * who, steps);
  nodes[2 * who] = leaf(&in);
  CBS list = get(&in);
  for(size_t i = 0; i < n; ++i) {
   steps[i].pub = get(&list);
   CBS boxes = get(&list);
   if(steps[i].node != at) continue;
   first = i;
   const size_t left = resolve(nodes, joins, steps[i].kid, to, 0);
   for(size_t j = 0; j < left; ++j) {
    const CBS a = get(&boxes), c = get(&boxes);
    if(!below(2 * s->self, to[j])) continue;
    from = to[j];
    enc = a;
    box = c;
   }
  }
  setparents(nodes, steps, n);
 }
 settle(s, me, now, nodes, count, root, ctx);
 if(path) {
  EVP_HPKE_KEY key = {};
  if(from & 1) nodekey(&key, now->path[level(from)]);
  unseal(commit, sizeof(commit), from & 1 ? &key : &me->leaf, "UpdatePathNode", view(ctx), enc, box);
  EVP_HPKE_KEY_cleanup(&key);
  for(size_t i = first; i < n; ++i) {
   memcpy(s->path[level(steps[i].node)], commit, 32);
   next(commit, commit, "path");
  }
 }
 get(&in);
 wire.len -= in.len;
 const CBS tag = get(&in);
 advance(s, me, now, commit, root, wire, joiner);
 if(CBS_mem_equal(&tag, s->tag + 1, 32)) return s;
 mlsfree(s);
 return nullptr;
}
mlsgroup *mlsjoin(const mlskeys *me, CBS in) {
 mlsgroup *s = fresh(nullptr);
 if(!s) return nullptr;
 CBB plain;
 CBB_init(&plain, 1024);
 defer CBB_cleanup(&plain);
 CBS nodes[nodecap], enc = {}, box = {}, path = {};
 uint32_t who = 0;
 uint8_t id[32], secrets[128], has = 0;
 ref(id, "KeyPackage Reference", view(&me->package));
 CBS_skip(&in, 2);
 CBS list = get(&in);
 const CBS sealed = get(&in);
 while(list.len) {
  const CBS to = get(&list), a = get(&list), c = get(&list);
  if(!CBS_mem_equal(&to, id, 32)) continue;
  enc = a;
  box = c;
 }
 CBS open = {secrets, unseal(secrets, sizeof(secrets), &me->init, "Welcome", sealed, enc, box)};
 const CBS joiner = get(&open);
 CBS_get_u8(&open, &has);
 if(has) path = get(&open);
 if(joiner.len == 32) aead(&plain, joiner.data, sealed, EVP_AEAD_CTX_open);
 CBS info = view(&plain), ctx = info;
 CBS_skip(&info, 4);
 get(&info);
 CBS_get_u64(&info, &s->epoch);
 get(&info);
 const CBS last = get(&info);
 get(&info);
 ctx.len -= info.len;
 add(&s->ctx, ctx);
 for(CBS exts = get(&info); exts.len;) {
  uint16_t kind = 0;
  CBS_get_u16(&exts, &kind);
  CBS ext = get(&exts);
  if(kind == 2) add(&s->tree, get(&ext));
 }
 const CBS tag = get(&info);
 CBS_get_u32(&info, &who);
 if(last.len != 32 || who >= leafcap) goto bad;
 memcpy(s->confirmed, last.data, 32);
 derive(s, me, joiner.data);
 if(!CBS_mem_equal(&tag, s->tag + 1, 32)) goto bad;
 readtree(view(&s->tree), nodes);
 const CBS own = packed(view(&me->package));
 while(s->self < leafcap && !CBS_mem_equal(&nodes[2 * s->self], own.data, own.len)) ++s->self;
 if(s->self == leafcap) goto bad;
 if(path.len != 32) return s;
 uint8_t secret[32];
 memcpy(secret, path.data, 32);
 for(size_t node = meet(2 * s->self, 2 * who); node < nodecap; node = up(node)) {
  if(!nodes[node].len) continue;
  memcpy(s->path[level(node)], secret, 32);
  next(secret, secret, "path");
 }
 return s;
bad:
 mlsfree(s);
 return nullptr;
}
