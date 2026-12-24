// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "mls.h"
#include <stddefer.h>
#include <stdlib.h>
#include <string.h>
enum { leafcap = 128, nodecap = 2 * leafcap - 1 };
typedef struct {
 size_t node, kid;
 bin pub;
 uint8_t key[65], wire[101], hash[32];
} step;
static const bool nobody[leafcap];
static bin view(const blob *b) { return (bin){b->buf, b->len}; }
static bin cut(bin *in, size_t n) {
 if(n > in->len) return *in = (bin){};
 const bin out = {in->data, n};
 in->data += n;
 in->len -= n;
 return out;
}
static uint64_t take(bin *in, size_t n) {
 const bin b = cut(in, n);
 return readbe(b.data, b.len);
}
static bin get(bin *in) {
 const size_t b = take(in, 1), n = (1U << (b >> 6)) - 1;
 return cut(in, (b & 63) << 8 * n | take(in, n));
}
static bool same(bin a, const uint8_t *b, size_t n) { return a.len == n && !memcmp(a.data, b, n); }
static uint8_t *more(blob *b, size_t n) {
 if(b->len + n > b->cap) {
  b->cap = (b->len + n) * 2;
  b->buf = realloc(b->buf, b->cap);
 }
 b->len += n;
 return b->buf + b->len - n;
}
static void bytes(blob *b, const void *data, size_t n) { memcpy(more(b, n), data, n); }
static void num(blob *b, uint64_t v, size_t n) {
 for(uint8_t *p = more(b, n); n--; v >>= 8) p[n] = (uint8_t)v;
}
static size_t head(size_t n) { return n < 64 ? 1 : n < 16384 ? 2 : 4; }
static void size(blob *out, size_t n) {
 if(n < 64) num(out, n, 1);
 else if(n < 16384) num(out, n | 0x4000, 2);
 else num(out, n | 0x80000000, 4);
}
static void add(blob *out, bin v) { bytes(out, v.data, v.len); }
static void put(blob *out, bin v) {
 size(out, v.len);
 add(out, v);
}
static void labeled(blob *out, const char *label, bin text) {
 const size_t n = strlen(label);
 size(out, n + 8);
 bytes(out, "MLS 1.0 ", 8);
 bytes(out, label, n);
 put(out, text);
}
static void hash(uint8_t out[32], bin a, bin b) {
 sha256ctx sha;
 sha256init(&sha);
 sha256add(&sha, a.data, a.len);
 sha256add(&sha, b.data, b.len);
 sha256end(&sha, out);
}
static void ref(uint8_t out[32], const char *label, bin text) {
 blob b = {};
 labeled(&b, label, text);
 hash(out, view(&b), (bin){});
 free(b.buf);
}
static void sign(blob *out, const mlskeys *me, const char *label, size_t at, bin tail) {
 uint8_t sum[32], sig[80];
 add(out, tail);
 ref(sum, label, (bin){out->buf + at, out->len - at});
 out->len -= tail.len;
 const size_t n = p256sign(&me->sign, sum, sig);
 put(out, (bin){sig, n});
}
static void mac(uint8_t out[32], const uint8_t key[32], bin text) { hmac256(out, key, text.data, text.len); }
void mlsexpand(uint8_t *out, size_t n, const uint8_t secret[32], const char *label, bin ctx) {
 blob info = {};
 num(&info, (uint16_t)n, 2);
 labeled(&info, label, ctx);
 hkdf(out, n, secret, info.buf, info.len);
 free(info.buf);
}
static void next(uint8_t out[32], const uint8_t secret[32], const char *label) { mlsexpand(out, 32, secret, label, (bin){}); }
static void nodekey(p256key *key, const uint8_t secret[32]) {
 uint8_t node[32];
 next(node, secret, "node");
 p256from(key, node);
}
static bin pub(const p256key *key, uint8_t out[65]) {
 memcpy(out, key->pub, 65);
 return (bin){out, 65};
}
static void seal(blob *out, bin to, const char *label, bin ctx, bin text) {
 uint8_t enc[65], box[84];
 blob info = {};
 labeled(&info, label, ctx);
 const size_t n = hpkeseal(to.data, info.buf, info.len, text.data, text.len, enc, box);
 put(out, (bin){enc, 65});
 put(out, (bin){box, n});
 free(info.buf);
}
static size_t unseal(uint8_t *out, const p256key *key, const char *label, bin ctx, bin enc, bin box) {
 blob info = {};
 labeled(&info, label, ctx);
 const size_t n = hpkeopen(key, info.buf, info.len, enc.data, enc.len, box.data, box.len, out);
 free(info.buf);
 return n;
}
static void sealedbox(blob *out, const uint8_t joiner[32], bin in, bool sealing) {
 uint8_t secret[32], key[16], nonce[12], *to = more(out, in.len + 16);
 mac(secret, joiner, (bin){(const uint8_t[32]){}, 32});
 next(secret, secret, "welcome");
 mlsexpand(key, 16, secret, "key", (bin){});
 mlsexpand(nonce, 12, secret, "nonce", (bin){});
 aead ctx;
 aeadinit(&ctx, aesgcm, key, 16);
 out->len = sealing ? aeadseal(&ctx, to, nonce, in.data, in.len, nullptr, 0) : aeadopen(&ctx, to, nonce, in.data, in.len);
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
static bin leaf(bin *in) {
 bin out = *in;
 get(in);
 get(in);
 cut(in, 2);
 for(int i = 0; i < 6; ++i) get(in);
 const uint64_t source = take(in, 1);
 if(source == 1) cut(in, 16);
 if(source == 3) get(in);
 get(in);
 get(in);
 out.len -= in->len;
 return out;
}
static bin packed(bin package) {
 cut(&package, 4);
 get(&package);
 return leaf(&package);
}
static size_t readtree(bin in, bin nodes[nodecap]) {
 size_t n = 0;
 memset(nodes, 0, nodecap * sizeof(*nodes));
 for(; in.len && n < nodecap; ++n) {
  if(!take(&in, 1)) continue;
  cut(&in, 1);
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
static void writetree(blob *out, const bin *nodes, size_t count, const bool *joins) {
 for(size_t i = 0; i < count; ++i) {
  bin node = nodes[i];
  num(out, node.len != 0, 1);
  if(!node.len) continue;
  num(out, i & 1 ? 2 : 1, 1);
  if(!(i & 1)) {
   add(out, node);
   continue;
  }
  put(out, get(&node));
  put(out, get(&node));
  bin old = get(&node);
  bool late[leafcap] = {};
  uint8_t list[4 * leafcap];
  size_t n = 0;
  while(old.len) {
   const uint64_t l = take(&old, 4);
   if(l < leafcap) late[l] = true;
  }
  for(uint32_t l = 0; l < leafcap; ++l) {
   if(!late[l] && (!joins[l] || !below(2 * l, i))) continue;
   writebe32(list + n, l);
   n += 4;
  }
  put(out, (bin){list, n});
 }
}
static void treehash(const bin *nodes, size_t i, uint8_t out[32]) {
 const size_t half = span(i) / 2;
 const uint8_t top[] = {half ? 2 : 1, 0, 0, 0, (uint8_t)(i / 2), nodes[i].len != 0};
 uint8_t kids[66] = {32};
 sha256ctx sha;
 sha256init(&sha);
 sha256add(&sha, top, half ? 1 : 5);
 sha256add(&sha, top + 5, 1);
 sha256add(&sha, nodes[i].data, nodes[i].len);
 if(half) {
  treehash(nodes, i - half, kids + 1);
  treehash(nodes, i + half, kids + 34);
  kids[33] = 32;
  sha256add(&sha, kids, sizeof(kids));
 }
 sha256end(&sha, out);
}
static size_t resolve(const bin *nodes, const bool *joins, size_t i, uint8_t to[nodecap], size_t n) {
 const size_t half = span(i) / 2;
 bin node = nodes[i];
 if(!node.len) return half ? resolve(nodes, joins, i + half, to, resolve(nodes, joins, i - half, to, n)) : n;
 if(n < nodecap && (half || !joins[i / 2])) to[n++] = (uint8_t)i;
 if(!half) return n;
 get(&node);
 get(&node);
 bin late = get(&node);
 while(late.len && n < nodecap) {
  const uint64_t l = take(&late, 4);
  if(l < leafcap && !joins[l]) to[n++] = (uint8_t)(2 * l);
 }
 return n;
}
static size_t climb(bin *nodes, size_t from, step *steps) {
 uint8_t to[nodecap];
 size_t n = 0;
 for(size_t i = from, node; (node = up(i)) < nodecap; i = node) {
  const size_t kid = 2 * node - i;
  nodes[node] = (bin){};
  if(steps && resolve(nodes, nobody, kid, to, 0)) steps[n++] = (step){.node = node, .kid = kid};
 }
 return n;
}
static void setparents(bin *nodes, step *steps, size_t n) {
 bin above = {};
 while(n) {
  step *s = &steps[--n];
  uint8_t kid[33] = {32};
  blob wire = {s->wire, 0, sizeof(s->wire)};
  put(&wire, s->pub);
  put(&wire, above);
  treehash(nodes, s->kid, kid + 1);
  hash(s->hash, view(&wire), (bin){kid, 33});
  num(&wire, 0, 1);
  nodes[s->node] = view(&wire);
  above = (bin){s->hash, 32};
 }
}
static mlsprop *find(mlsprop *queue, bin *refs) {
 cut(refs, 1);
 const bin id = get(refs);
 while(queue && !same(id, queue->ref, 32)) queue = queue->next;
 return queue;
}
static size_t change(mlsprop *queue, bin refs, bin nodes[nodecap], const mlsgroup *now, bool joins[leafcap], blob *tree) {
 size_t count = readtree(view(&now->tree), nodes);
 for(bin left = refs; left.len;) {
  const mlsprop *p = find(queue, &left);
  if(!p || p->package.len || p->leaf >= leafcap) continue;
  climb(nodes, 2 * p->leaf, nullptr);
  nodes[2 * p->leaf] = (bin){};
 }
 while(count && !nodes[count - 1].len) --count;
 for(bin left = refs; left.len;) {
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
static bin confirmed(const mlsgroup *s) { return (bin){s->confirmed, s->epoch ? 32 : 0}; }
static void context(blob *out, const mlskeys *me, uint64_t epoch, const uint8_t root[32], bin transcript) {
 num(out, 0x10002, 4);
 num(out, 8, 1);
 num(out, me->channel, 8);
 num(out, epoch, 8);
 put(out, (bin){root, 32});
 put(out, transcript);
 put(out, view(&me->ext));
}
static void settle(mlsgroup *s, const mlskeys *me, const mlsgroup *now, const bin *nodes, size_t count, uint8_t root[32], blob *ctx) {
 size_t top = 2;
 while(top <= count) top *= 2;
 writetree(&s->tree, nodes, count, nobody);
 treehash(nodes, top / 2 - 1, root);
 context(ctx, me, s->epoch, root, confirmed(now));
}
static void derive(mlsgroup *s, const mlskeys *me, const uint8_t joiner[32]) {
 uint8_t key[32], epoch[32], user[32];
 mac(key, joiner, (bin){(const uint8_t[32]){}, 32});
 mlsexpand(epoch, 32, key, "epoch", view(&s->ctx));
 next(s->init, epoch, "init");
 next(s->member, epoch, "membership");
 next(key, epoch, "confirm");
 s->tag[0] = 32;
 mac(s->tag + 1, key, confirmed(s));
 hash(s->interim, confirmed(s), (bin){s->tag, 33});
 next(key, epoch, "exporter");
 next(key, key, "Discord Secure Frames v0");
 sha256(user, &me->user, 8);
 mlsexpand(s->media, 16, key, "exported", (bin){user, 32});
}
static void advance(mlsgroup *s, const mlskeys *me, const mlsgroup *now, const uint8_t commit[32], const uint8_t root[32], bin wire, uint8_t joiner[32]) {
 uint8_t pre[32];
 cut(&wire, 2);
 hash(s->confirmed, (bin){now->interim, 32}, wire);
 context(&s->ctx, me, s->epoch, root, confirmed(s));
 mac(pre, now->init, (bin){commit, 32});
 mlsexpand(joiner, 32, pre, "joiner", view(&s->ctx));
 derive(s, me, joiner);
}
static mlsgroup *fresh(const mlsgroup *now) {
 mlsgroup *s = calloc(1, sizeof(*s));
 if(now) {
  s->epoch = now->epoch + 1;
  s->self = now->self;
  memcpy(s->path, now->path, sizeof(s->path));
 }
 return s;
}
void mlsfree(mlsgroup *s) {
 if(!s) return;
 free(s->ctx.buf);
 free(s->tree.buf);
 free(s);
}
static void drop(blob *b, size_t n) {
 while(n) free(b[--n].buf);
}
static void leafnode(blob *out, const mlskeys *me, const p256key *key, bin source, bin tail) {
 const size_t at = out->len;
 uint8_t raw[65];
 put(out, pub(key, raw));
 num(out, 0x4041, 2);
 bytes(out, me->sign.pub, 65);
 num(out, 1, 2);
 num(out, 8, 1);
 num(out, me->user, 8);
 bytes(out, (const uint8_t[]){2, 0, 1, 2, 0, 2, 0, 0, 2, 0, 1}, 11);
 add(out, source);
 num(out, 0, 1);
 sign(out, me, "LeafNodeTBS", at, tail);
}
void freshkeys(mlskeys *me) {
 uint8_t raw[65];
 p256new(&me->sign);
 p256new(&me->leaf);
 p256new(&me->init);
 num(&me->package, 0x10002, 4);
 put(&me->package, pub(&me->init, raw));
 leafnode(&me->package, me, &me->leaf, (bin){(const uint8_t[17]){1, [9] = 255, 255, 255, 255, 255, 255, 255, 255}, 17}, (bin){});
 num(&me->package, 0, 1);
 sign(&me->package, me, "KeyPackageTBS", 0, (bin){});
}
void mlsdrop(mlskeys *me) {
 free(me->package.buf);
 *me = (mlskeys){.user = me->user, .channel = me->channel, .ext = me->ext};
}
void mlssender(mlskeys *me, bin sender) {
 free(me->ext.buf);
 me->ext = (blob){};
 num(&me->ext, 5, 2);
 size(&me->ext, sender.len + head(sender.len));
 put(&me->ext, sender);
}
void mlspropose(mlsprop **queue, uint64_t epoch, bin in) {
 const bool revoke = take(&in, 1);
 in = get(&in);
 while(in.len && revoke) {
  const bin id = get(&in);
  mlsprop **at = queue;
  while(*at && !same(id, (*at)->ref, 32)) at = &(*at)->next;
  mlsprop *old = *at;
  if(old) *at = old->next;
  free(old);
 }
 while(*queue) queue = &(*queue)->next;
 while(in.len) {
  bin all = in;
  uint32_t target = 0;
  cut(&in, 4);
  get(&in);
  const uint64_t when = take(&in, 8);
  cut(&in, 5);
  get(&in);
  cut(&in, 1);
  const bool joins = take(&in, 2) == 1;
  bin package = in;
  if(joins) {
   cut(&in, 4);
   get(&in);
   leaf(&in);
   get(&in);
   get(&in);
  } else target = (uint32_t)take(&in, 4);
  package.len = joins ? package.len - in.len : 0;
  get(&in);
  all.len -= in.len;
  if(when != epoch) continue;
  mlsprop *p = malloc(sizeof(*p) + package.len);
  *p = (mlsprop){.leaf = target, .package = {(const uint8_t *)(p + 1), package.len}};
  memcpy(p + 1, package.data, package.len);
  cut(&all, 2);
  ref(p->ref, "Proposal Reference", all);
  *queue = p;
  queue = &p->next;
 }
}
mlsgroup *mlsstart(const mlskeys *me) {
 mlsgroup *s = fresh(nullptr);
 const bin own = packed(view(&me->package));
 uint8_t root[32], joiner[32];
 writetree(&s->tree, &own, 1, nobody);
 treehash(&own, 0, root);
 context(&s->ctx, me, 0, root, (bin){});
 randbytes(joiner, 32);
 derive(s, me, joiner);
 return s;
}
static void welcome(blob *out, const mlskeys *me, const mlsgroup *s, const mlsprop *queue, bool path, const uint8_t joiner[32]) {
 blob b[3] = {}, *info = &b[0], *box = &b[1], *list = &b[2];
 defer drop(b, 3);
 const size_t tree = s->tree.len, data = tree + head(tree);
 add(info, view(&s->ctx));
 size(info, 2 + head(data) + data);
 num(info, 2, 2);
 size(info, data);
 put(info, view(&s->tree));
 bytes(info, s->tag, 33);
 num(info, s->self, 4);
 sign(info, me, "GroupInfoTBS", 0, (bin){});
 sealedbox(box, joiner, view(info), true);
 for(; queue; queue = queue->next) {
  bin package = queue->package;
  if(!package.len) continue;
  uint8_t id[32], secrets[68] = {32};
  memcpy(secrets + 1, joiner, 32);
  if(path) {
   secrets[33] = 1;
   secrets[34] = 32;
   memcpy(secrets + 35, s->path[level(meet(2 * s->self, 2 * queue->leaf))], 32);
  }
  ref(id, "KeyPackage Reference", package);
  put(list, (bin){id, 32});
  cut(&package, 4);
  seal(list, get(&package), "Welcome", view(box), (bin){secrets, path ? 68 : 35});
 }
 if(!list->len) return;
 num(out, 2, 2);
 put(out, view(list));
 put(out, view(box));
}
mlsgroup *mlscommit(const mlskeys *me, const mlsgroup *now, mlsprop *queue, blob *out) {
 mlsgroup *s = fresh(now);
 blob b[6] = {}, *refs = &b[0], *tree = &b[1], *path = &b[2], *list = &b[3], *ctx = &b[4], *auth = &b[5];
 defer drop(b, 6);
 bin nodes[nodecap];
 step steps[7];
 size_t n = 0;
 bool joins[leafcap] = {}, gone = false;
 uint8_t commit[32] = {}, root[32], joiner[32], sum[32], to[nodecap];
 for(const mlsprop *p = queue; p; p = p->next) {
  num(refs, 0x220, 2);
  bytes(refs, p->ref, 32);
  gone |= !p->package.len;
 }
 const size_t count = change(queue, view(refs), nodes, now, joins, tree);
 if(gone) {
  uint8_t source[34] = {3}, tail[13];
  n = climb(nodes, 2 * s->self, steps);
  randbytes(commit, 32);
  nodekey(&s->leaf, commit);
  for(size_t i = 0; i < n; ++i) {
   p256key key;
   next(commit, commit, "path");
   memcpy(s->path[level(steps[i].node)], commit, 32);
   nodekey(&key, commit);
   steps[i].pub = pub(&key, steps[i].key);
  }
  next(commit, commit, "path");
  setparents(nodes, steps, n);
  if(n) {
   source[1] = 32;
   memcpy(source + 2, steps[0].hash, 32);
  }
  memcpy(tail, now->ctx.buf + 4, 9);
  writebe32(tail + 9, s->self);
  leafnode(path, me, &s->leaf, (bin){source, n ? 34 : 2}, (bin){tail, 13});
  nodes[2 * s->self] = view(path);
 }
 settle(s, me, now, nodes, count, root, ctx);
 for(size_t i = 0; i < n; ++i) {
  const size_t left = resolve(nodes, joins, steps[i].kid, to, 0);
  put(list, steps[i].pub);
  size(list, 116 * left);
  for(size_t j = 0; j < left; ++j) {
   bin node = nodes[to[j]];
   seal(list, get(&node), "UpdatePathNode", view(ctx), (bin){s->path[level(steps[i].node)], 32});
  }
 }
 if(gone) put(path, view(list));
 num(out, 0x10001, 4);
 bytes(out, now->ctx.buf + 4, 17);
 num(out, 1, 1);
 num(out, s->self, 4);
 num(out, 3, 2);
 put(out, view(refs));
 num(out, gone, 1);
 add(out, view(path));
 add(auth, view(out));
 add(auth, view(&now->ctx));
 const size_t at = out->len;
 sign(out, me, "FramedContentTBS", 0, view(&now->ctx));
 advance(s, me, now, commit, root, view(out), joiner);
 bytes(out, s->tag, 33);
 bytes(auth, out->buf + at, out->len - at);
 mac(sum, now->member, view(auth));
 put(out, (bin){sum, 32});
 welcome(out, me, s, queue, gone, joiner);
 return s;
}
mlsgroup *mlsapply(const mlskeys *me, const mlsgroup *now, mlsprop *queue, bin in) {
 mlsgroup *s = fresh(now);
 blob b[2] = {}, *tree = &b[0], *ctx = &b[1];
 defer drop(b, 2);
 bin nodes[nodecap], wire = in, enc = {}, box = {};
 step steps[7];
 size_t n = 0, first = 0, from = 0;
 bool joins[leafcap] = {};
 uint8_t commit[48] = {}, root[32], joiner[32], to[nodecap];
 cut(&in, 4);
 get(&in);
 cut(&in, 9);
 const size_t who = take(&in, 4);
 get(&in);
 cut(&in, 1);
 const size_t count = change(queue, get(&in), nodes, now, joins, tree);
 const bool path = take(&in, 1);
 if(path && who < leafcap) {
  const size_t at = meet(2 * s->self, 2 * who);
  n = climb(nodes, 2 * who, steps);
  nodes[2 * who] = leaf(&in);
  bin list = get(&in);
  for(size_t i = 0; i < n; ++i) {
   bin key = get(&list), boxes = get(&list);
   steps[i].pub = cut(&key, 65);
   if(steps[i].node != at) continue;
   first = i;
   const size_t left = resolve(nodes, joins, steps[i].kid, to, 0);
   for(size_t j = 0; j < left; ++j) {
    const bin a = get(&boxes), c = get(&boxes);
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
  p256key key;
  if(from & 1) nodekey(&key, now->path[level(from)]);
  unseal(commit, from & 1 ? &key : &me->leaf, "UpdatePathNode", view(ctx), enc, box);
  for(size_t i = first; i < n; ++i) {
   memcpy(s->path[level(steps[i].node)], commit, 32);
   next(commit, commit, "path");
  }
 }
 get(&in);
 wire.len -= in.len;
 const bin tag = get(&in);
 advance(s, me, now, commit, root, wire, joiner);
 if(same(tag, s->tag + 1, 32)) return s;
 mlsfree(s);
 return nullptr;
}
mlsgroup *mlsjoin(const mlskeys *me, bin in) {
 mlsgroup *s = fresh(nullptr);
 blob plain = {};
 defer free(plain.buf);
 bin nodes[nodecap], enc = {}, box = {}, path = {};
 uint8_t id[32], secrets[128];
 ref(id, "KeyPackage Reference", view(&me->package));
 cut(&in, 2);
 bin list = get(&in);
 const bin sealed = get(&in);
 while(list.len) {
  const bin to = get(&list), a = get(&list), c = get(&list);
  if(!same(to, id, 32)) continue;
  enc = a;
  box = c;
 }
 bin open = {secrets, unseal(secrets, &me->init, "Welcome", sealed, enc, box)};
 const bin joiner = get(&open);
 if(take(&open, 1)) path = get(&open);
 if(joiner.len == 32) sealedbox(&plain, joiner.data, sealed, false);
 bin info = view(&plain), ctx = info;
 cut(&info, 4);
 get(&info);
 s->epoch = take(&info, 8);
 get(&info);
 const bin last = get(&info);
 get(&info);
 ctx.len -= info.len;
 add(&s->ctx, ctx);
 for(bin exts = get(&info); exts.len;) {
  const uint64_t kind = take(&exts, 2);
  bin ext = get(&exts);
  if(kind == 2) add(&s->tree, get(&ext));
 }
 const bin tag = get(&info);
 const size_t who = take(&info, 4);
 if(last.len != 32 || who >= leafcap) goto bad;
 memcpy(s->confirmed, last.data, 32);
 derive(s, me, joiner.data);
 if(!same(tag, s->tag + 1, 32)) goto bad;
 readtree(view(&s->tree), nodes);
 const bin own = packed(view(&me->package));
 while(s->self < leafcap && !same(nodes[2 * s->self], own.data, own.len)) ++s->self;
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
