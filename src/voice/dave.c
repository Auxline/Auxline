// SPDX-License-Identifier: Apache-2.0
#include "voice/voice.h"
typedef struct {
 const u8 *data;
 uz len;
} bin;
typedef struct {
 u8 *buf;
 uz len, cap;
} blob;
typedef struct {
 u64 user, channel;
 p256key sign, leaf, init;
 blob package, ext;
} mlskeys;
typedef struct {
 u64 epoch;
 u32 self;
 blob ctx, tree;
 p256key leaf;
 u8 path[8][32], init[32], member[32], confirmed[32], interim[32], media[32], tag[33];
} mlsgroup;
typedef struct mlsprop {
 struct mlsprop *next;
 u8 ref[32];
 u32 leaf;
 bin package;
} mlsprop;
enum { leafcap= 128, nodecap= 2 * leafcap - 1 };
typedef struct {
 uz node, kid;
 bin pub;
 u8 key[65], wire[101], hash[32];
} step;
static const bool nobody[leafcap];
static bin view(const blob *b) { return (bin){b->buf, b->len}; }
static bin cut(bin *in, uz n) {
 if(n > in->len) return *in= (bin){};
 const bin out= {in->data, n};
 in->data+= n;
 in->len-= n;
 return out;
}
static u64 take(bin *in, uz n) {
 const bin b= cut(in, n);
 return readbe(b.data, b.len);
}
static bin get(bin *in) {
 const uz b= take(in, 1), n= (1U << (b >> 6)) - 1;
 return cut(in, (b & 63) << 8 * n | take(in, n));
}
static bool same(bin a, const u8 *b, uz n) { return a.len == n && !memcmp(a.data, b, n); }
static u8 *more(blob *b, uz n) {
 if(b->len + n > b->cap) b->buf= growarray(b->buf, &b->cap, b->len + n, 256, 1);
 b->len+= n;
 return b->buf + b->len - n;
}
static void bytes(blob *b, const void *data, uz n) { memcpy(more(b, n), data, n); }
static void num(blob *b, u64 v, uz n) {
 for(u8 *p= more(b, n); n--; v>>= 8) p[n]= (u8)v;
}
static uz head(uz n) { return n < 64 ? 1 : n < 16384 ? 2 : 4; }
static void size(blob *out, uz n) {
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
 const uz n= strlen(label);
 size(out, n + 8);
 bytes(out, "MLS 1.0 ", 8);
 bytes(out, label, n);
 put(out, text);
}
static void hash(u8 out[32], bin a, bin b) {
 shactx sha;
 shainit(&sha);
 shaadd(&sha, a.data, a.len);
 shaadd(&sha, b.data, b.len);
 shaend(&sha, out);
}
static void ref(u8 out[32], const char *label, bin text) {
 blob b= {};
 labeled(&b, label, text);
 hash(out, view(&b), (bin){});
 free(b.buf);
}
static void sign(blob *out, const mlskeys *me, const char *label, uz at, bin tail) {
 u8 sum[32], sig[80];
 add(out, tail);
 ref(sum, label, (bin){out->buf + at, out->len - at});
 out->len-= tail.len;
 const uz n= p256sign(&me->sign, sum, sig);
 put(out, (bin){sig, n});
}
static void mac(u8 out[32], const u8 key[32], bin text) { hmac256(out, key, text.data, text.len); }
static void mlsexpand(u8 *out, uz n, const u8 secret[32], const char *label, bin ctx) {
 blob info= {};
 num(&info, (u16)n, 2);
 labeled(&info, label, ctx);
 hkdf(out, n, secret, info.buf, info.len);
 free(info.buf);
}
static void next(u8 out[32], const u8 secret[32], const char *label) { mlsexpand(out, 32, secret, label, (bin){}); }
static void nodekey(p256key *key, const u8 secret[32]) {
 u8 node[32];
 next(node, secret, "node");
 p256from(key, node);
}
static bin pub(const p256key *key) { return (bin){key->pub, 65}; }
static void seal(blob *out, bin to, const char *label, bin ctx, bin text) {
 u8 enc[65], box[84];
 blob info= {};
 labeled(&info, label, ctx);
 const uz n= hpkeseal(to.data, info.buf, info.len, text.data, text.len, enc, box);
 put(out, (bin){enc, 65});
 put(out, (bin){box, n});
 free(info.buf);
}
static uz unseal(u8 *out, const p256key *key, const char *label, bin ctx, bin enc, bin box) {
 blob info= {};
 labeled(&info, label, ctx);
 const uz n= hpkeopen(key, info.buf, info.len, enc.data, enc.len, box.data, box.len, out);
 free(info.buf);
 return n;
}
static void sealedbox(blob *out, const u8 joiner[32], bin in, bool sealing) {
 u8 secret[32], key[16], nonce[12], *to= more(out, in.len + 16);
 mac(secret, joiner, (bin){(const u8[32]){}, 32});
 next(secret, secret, "welcome");
 mlsexpand(key, 16, secret, "key", (bin){});
 mlsexpand(nonce, 12, secret, "nonce", (bin){});
 aead ctx;
 aeadinit(&ctx, key, 16, 16);
 out->len= sealing ? aeadseal(&ctx, to, nonce, in.data, in.len, nullptr, 0) : aeadopen(&ctx, to, nonce, in.data, in.len);
}
static unsigned level(uz i) {
 unsigned n= 0;
 while(i >> n & 1) ++n;
 return n;
}
static uz span(uz i) { return (uz)1 << level(i); }
static uz up(uz i) {
 const uz s= span(i);
 return i & 2 * s ? i - s : i + s;
}
static bool below(uz i, uz node) { return i + span(node) > node && i < node + span(node); }
static uz meet(uz a, uz b) {
 do a= up(a);
 while(!below(b, a));
 return a;
}
static bin leaf(bin *in) {
 bin out= *in;
 get(in);
 get(in);
 cut(in, 2);
 for(int i= 0; i < 6; ++i) get(in);
 const u64 source= take(in, 1);
 if(source == 1) cut(in, 16);
 if(source == 3) get(in);
 get(in);
 get(in);
 out.len-= in->len;
 return out;
}
static bin packed(bin package) {
 cut(&package, 4);
 get(&package);
 return leaf(&package);
}
static uz readtree(bin in, bin nodes[nodecap]) {
 uz n= 0;
 memset(nodes, 0, nodecap * sizeof(*nodes));
 for(; in.len; ++n) {
  if(!take(&in, 1)) continue;
  cut(&in, 1);
  nodes[n]= in;
  if(n & 1) {
   get(&in);
   get(&in);
   get(&in);
  } else leaf(&in);
  nodes[n].len-= in.len;
 }
 return n;
}
static void writetree(blob *out, const bin *nodes, uz count, const bool *joins) {
 for(uz i= 0; i < count; ++i) {
  bin node= nodes[i];
  num(out, node.len != 0, 1);
  if(!node.len) continue;
  num(out, i & 1 ? 2 : 1, 1);
  if(!(i & 1)) {
   add(out, node);
   continue;
  }
  put(out, get(&node));
  put(out, get(&node));
  bin old= get(&node);
  bool late[leafcap]= {};
  u8 list[4 * leafcap];
  uz n= 0;
  while(old.len) late[take(&old, 4)]= true;
  for(u32 l= 0; l < leafcap; ++l) {
   if(!late[l] && (!joins[l] || !below(2 * l, i))) continue;
   writebe32(list + n, l);
   n+= 4;
  }
  put(out, (bin){list, n});
 }
}
static void treehash(const bin *nodes, uz i, u8 out[32]) {
 const uz half= span(i) / 2;
 const u8 top[]= {half ? 2 : 1, 0, 0, 0, (u8)(i / 2), nodes[i].len != 0};
 u8 kids[66]= {32};
 shactx sha;
 shainit(&sha);
 shaadd(&sha, top, half ? 1 : 5);
 shaadd(&sha, top + 5, 1);
 shaadd(&sha, nodes[i].data, nodes[i].len);
 if(half) {
  treehash(nodes, i - half, kids + 1);
  treehash(nodes, i + half, kids + 34);
  kids[33]= 32;
  shaadd(&sha, kids, sizeof(kids));
 }
 shaend(&sha, out);
}
static uz resolve(const bin *nodes, const bool *joins, uz i, u8 to[nodecap], uz n) {
 const uz half= span(i) / 2;
 bin node= nodes[i];
 if(!node.len) return half ? resolve(nodes, joins, i + half, to, resolve(nodes, joins, i - half, to, n)) : n;
 if(half || !joins[i / 2]) to[n++]= (u8)i;
 if(!half) return n;
 get(&node);
 get(&node);
 bin late= get(&node);
 while(late.len) {
  const u64 l= take(&late, 4);
  if(!joins[l]) to[n++]= (u8)(2 * l);
 }
 return n;
}
static uz climb(bin *nodes, uz from, step *steps) {
 u8 to[nodecap];
 uz n= 0;
 for(uz i= from, node; (node= up(i)) < nodecap; i= node) {
  const uz kid= 2 * node - i;
  nodes[node]= (bin){};
  if(steps && resolve(nodes, nobody, kid, to, 0)) steps[n++]= (step){.node= node, .kid= kid};
 }
 return n;
}
static void linkup(bin *nodes, step *steps, uz n) {
 bin above= {};
 while(n) {
  step *s= &steps[--n];
  u8 kid[33]= {32};
  blob wire= {s->wire, 0, sizeof(s->wire)};
  put(&wire, s->pub);
  put(&wire, above);
  treehash(nodes, s->kid, kid + 1);
  hash(s->hash, view(&wire), (bin){kid, 33});
  num(&wire, 0, 1);
  nodes[s->node]= view(&wire);
  above= (bin){s->hash, 32};
 }
}
static mlsprop *find(mlsprop *queue, bin *refs) {
 cut(refs, 1);
 const bin id= get(refs);
 while(queue && !same(id, queue->ref, 32)) queue= queue->next;
 return queue;
}
static uz change(mlsprop *queue, bin refs, bin nodes[nodecap], const mlsgroup *now, bool joins[leafcap], blob *tree) {
 uz count= readtree(view(&now->tree), nodes);
 for(bin left= refs; left.len;) {
  const mlsprop *p= find(queue, &left);
  if(!p || p->package.len) continue;
  climb(nodes, 2 * p->leaf, nullptr);
  nodes[2 * p->leaf]= (bin){};
 }
 while(count && !nodes[count - 1].len) --count;
 for(bin left= refs; left.len;) {
  mlsprop *p= find(queue, &left);
  if(!p || !p->package.len) continue;
  u32 at= 0;
  while(nodes[2 * at].len) ++at;
  nodes[2 * at]= packed(p->package);
  joins[at]= true;
  p->leaf= at;
  if(2 * at >= count) count= 2 * at + 1;
 }
 writetree(tree, nodes, count, joins);
 return readtree(view(tree), nodes);
}
static bin confirmed(const mlsgroup *s) { return (bin){s->confirmed, s->epoch ? 32 : 0}; }
static void context(blob *out, const mlskeys *me, u64 epoch, const u8 root[32], bin transcript) {
 num(out, 0x10002, 4);
 num(out, 8, 1);
 num(out, me->channel, 8);
 num(out, epoch, 8);
 put(out, (bin){root, 32});
 put(out, transcript);
 put(out, view(&me->ext));
}
static void settle(mlsgroup *s, const mlskeys *me, const mlsgroup *now, const bin *nodes, uz count, u8 root[32], blob *ctx) {
 uz top= 2;
 while(top <= count) top*= 2;
 writetree(&s->tree, nodes, count, nobody);
 treehash(nodes, top / 2 - 1, root);
 context(ctx, me, s->epoch, root, confirmed(now));
}
static void derive(mlsgroup *s, const mlskeys *me, const u8 joiner[32]) {
 u8 key[32], epoch[32], user[32];
 mac(key, joiner, (bin){(const u8[32]){}, 32});
 mlsexpand(epoch, 32, key, "epoch", view(&s->ctx));
 next(s->init, epoch, "init");
 next(s->member, epoch, "membership");
 next(key, epoch, "confirm");
 s->tag[0]= 32;
 mac(s->tag + 1, key, confirmed(s));
 hash(s->interim, confirmed(s), (bin){s->tag, 33});
 next(key, epoch, "exporter");
 next(key, key, "Discord Secure Frames v0");
 sha256(user, &me->user, 8);
 mlsexpand(s->media, 16, key, "exported", (bin){user, 32});
}
static void advance(mlsgroup *s, const mlskeys *me, const mlsgroup *now, const u8 commit[32], const u8 root[32], bin wire, u8 joiner[32]) {
 u8 pre[32];
 cut(&wire, 2);
 hash(s->confirmed, (bin){now->interim, 32}, wire);
 context(&s->ctx, me, s->epoch, root, confirmed(s));
 mac(pre, now->init, (bin){commit, 32});
 mlsexpand(joiner, 32, pre, "joiner", view(&s->ctx));
 derive(s, me, joiner);
}
static mlsgroup *fresh(const mlsgroup *now) {
 mlsgroup *s= calloc(1, sizeof(*s));
 if(now) {
  s->epoch= now->epoch + 1;
  s->self= now->self;
  memcpy(s->path, now->path, sizeof(s->path));
 }
 return s;
}
static void mlsfree(mlsgroup *s) {
 if(!s) return;
 free(s->ctx.buf);
 free(s->tree.buf);
 free(s);
}
static void drop(blob *b, uz n) {
 while(n) free(b[--n].buf);
}
static void leafnode(blob *out, const mlskeys *me, const p256key *key, bin source, bin tail) {
 const uz at= out->len;
 put(out, pub(key));
 num(out, 0x4041, 2);
 bytes(out, me->sign.pub, 65);
 num(out, 1, 2);
 num(out, 8, 1);
 num(out, me->user, 8);
 bytes(out, (const u8[]){2, 0, 1, 2, 0, 2, 0, 0, 2, 0, 1}, 11);
 add(out, source);
 num(out, 0, 1);
 sign(out, me, "LeafNodeTBS", at, tail);
}
static void freshkeys(mlskeys *me) {
 p256new(&me->sign);
 p256new(&me->leaf);
 p256new(&me->init);
 num(&me->package, 0x10002, 4);
 put(&me->package, pub(&me->init));
 leafnode(&me->package, me, &me->leaf, (bin){(const u8[17]){1, [9]= 255, 255, 255, 255, 255, 255, 255, 255}, 17}, (bin){});
 num(&me->package, 0, 1);
 sign(&me->package, me, "KeyPackageTBS", 0, (bin){});
}
static void mlsdrop(mlskeys *me) {
 free(me->package.buf);
 *me= (mlskeys){.user= me->user, .channel= me->channel, .ext= me->ext};
}
static void mlssender(mlskeys *me, bin sender) {
 free(me->ext.buf);
 me->ext= (blob){};
 num(&me->ext, 5, 2);
 size(&me->ext, sender.len + head(sender.len));
 put(&me->ext, sender);
}
static void mlsoffer(mlsprop **queue, u64 epoch, bin in) {
 const bool revoke= take(&in, 1);
 in= get(&in);
 while(in.len && revoke) {
  const bin id= get(&in);
  mlsprop **at= queue;
  while(*at && !same(id, (*at)->ref, 32)) at= &(*at)->next;
  mlsprop *old= *at;
  if(old) *at= old->next;
  free(old);
 }
 while(*queue) queue= &(*queue)->next;
 while(in.len) {
  bin all= in;
  u32 target= 0;
  cut(&in, 4);
  get(&in);
  const u64 when= take(&in, 8);
  cut(&in, 5);
  get(&in);
  cut(&in, 1);
  const bool joins= take(&in, 2) == 1;
  bin package= in;
  if(joins) {
   cut(&in, 4);
   get(&in);
   leaf(&in);
   get(&in);
   get(&in);
  } else target= (u32)take(&in, 4);
  package.len= joins ? package.len - in.len : 0;
  get(&in);
  all.len-= in.len;
  if(when != epoch) continue;
  mlsprop *p= malloc(sizeof(*p) + package.len);
  *p= (mlsprop){.leaf= target, .package= {(const u8 *)(p + 1), package.len}};
  memcpy(p + 1, package.data, package.len);
  cut(&all, 2);
  ref(p->ref, "Proposal Reference", all);
  *queue= p;
  queue= &p->next;
 }
}
static mlsgroup *mlsstart(const mlskeys *me) {
 mlsgroup *s= fresh(nullptr);
 const bin own= packed(view(&me->package));
 u8 root[32], joiner[32];
 writetree(&s->tree, &own, 1, nobody);
 treehash(&own, 0, root);
 context(&s->ctx, me, 0, root, (bin){});
 getrandom(joiner, 32, 0);
 derive(s, me, joiner);
 return s;
}
static void welcome(blob *out, const mlskeys *me, const mlsgroup *s, const mlsprop *queue, bool path, const u8 joiner[32]) {
 blob b[3]= {}, *info= &b[0], *box= &b[1], *list= &b[2];
 defer drop(b, 3);
 const uz tree= s->tree.len, data= tree + head(tree);
 add(info, view(&s->ctx));
 size(info, 2 + head(data) + data);
 num(info, 2, 2);
 size(info, data);
 put(info, view(&s->tree));
 bytes(info, s->tag, 33);
 num(info, s->self, 4);
 sign(info, me, "GroupInfoTBS", 0, (bin){});
 sealedbox(box, joiner, view(info), true);
 for(; queue; queue= queue->next) {
  bin package= queue->package;
  if(!package.len) continue;
  u8 id[32], secrets[68]= {32};
  memcpy(secrets + 1, joiner, 32);
  if(path) {
   secrets[33]= 1;
   secrets[34]= 32;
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
static mlsgroup *mlscommit(const mlskeys *me, const mlsgroup *now, mlsprop *queue, blob *out) {
 mlsgroup *s= fresh(now);
 blob b[6]= {}, *refs= &b[0], *tree= &b[1], *path= &b[2], *list= &b[3], *ctx= &b[4], *auth= &b[5];
 defer drop(b, 6);
 bin nodes[nodecap];
 step steps[7];
 uz n= 0;
 bool joins[leafcap]= {}, gone= false;
 u8 commit[32]= {}, root[32], joiner[32], sum[32], to[nodecap];
 for(const mlsprop *p= queue; p; p= p->next) {
  num(refs, 0x220, 2);
  bytes(refs, p->ref, 32);
  gone|= !p->package.len;
 }
 const uz count= change(queue, view(refs), nodes, now, joins, tree);
 if(gone) {
  u8 source[34]= {3}, tail[13];
  n= climb(nodes, 2 * s->self, steps);
  getrandom(commit, 32, 0);
  nodekey(&s->leaf, commit);
  for(uz i= 0; i < n; ++i) {
   p256key key;
   next(commit, commit, "path");
   memcpy(s->path[level(steps[i].node)], commit, 32);
   nodekey(&key, commit);
   memcpy(steps[i].key, key.pub, 65);
   steps[i].pub= (bin){steps[i].key, 65};
  }
  next(commit, commit, "path");
  linkup(nodes, steps, n);
  if(n) {
   source[1]= 32;
   memcpy(source + 2, steps[0].hash, 32);
  }
  memcpy(tail, now->ctx.buf + 4, 9);
  writebe32(tail + 9, s->self);
  leafnode(path, me, &s->leaf, (bin){source, n ? 34 : 2}, (bin){tail, 13});
  nodes[2 * s->self]= view(path);
 }
 settle(s, me, now, nodes, count, root, ctx);
 for(uz i= 0; i < n; ++i) {
  const uz left= resolve(nodes, joins, steps[i].kid, to, 0);
  put(list, steps[i].pub);
  size(list, 116 * left);
  for(uz j= 0; j < left; ++j) {
   bin node= nodes[to[j]];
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
 const uz at= out->len;
 sign(out, me, "FramedContentTBS", 0, view(&now->ctx));
 advance(s, me, now, commit, root, view(out), joiner);
 bytes(out, s->tag, 33);
 bytes(auth, out->buf + at, out->len - at);
 mac(sum, now->member, view(auth));
 put(out, (bin){sum, 32});
 welcome(out, me, s, queue, gone, joiner);
 return s;
}
static mlsgroup *mlsapply(const mlskeys *me, const mlsgroup *now, mlsprop *queue, bin in) {
 mlsgroup *s= fresh(now);
 blob b[2]= {}, *tree= &b[0], *ctx= &b[1];
 defer drop(b, 2);
 bin nodes[nodecap], wire= in, enc= {}, box= {};
 step steps[7];
 uz n= 0, first= 0, from= 0;
 bool joins[leafcap]= {};
 u8 commit[48]= {}, root[32], joiner[32], to[nodecap];
 cut(&in, 4);
 get(&in);
 cut(&in, 9);
 const uz who= take(&in, 4);
 get(&in);
 cut(&in, 1);
 const uz count= change(queue, get(&in), nodes, now, joins, tree);
 const bool path= take(&in, 1);
 if(path) {
  const uz at= meet(2 * s->self, 2 * who);
  n= climb(nodes, 2 * who, steps);
  nodes[2 * who]= leaf(&in);
  bin list= get(&in);
  for(uz i= 0; i < n; ++i) {
   bin key= get(&list), boxes= get(&list);
   steps[i].pub= cut(&key, 65);
   if(steps[i].node != at) continue;
   first= i;
   const uz left= resolve(nodes, joins, steps[i].kid, to, 0);
   for(uz j= 0; j < left; ++j) {
    const bin a= get(&boxes), c= get(&boxes);
    if(!below(2 * s->self, to[j])) continue;
    from= to[j];
    enc= a;
    box= c;
   }
  }
  linkup(nodes, steps, n);
 }
 settle(s, me, now, nodes, count, root, ctx);
 if(path) {
  p256key key;
  if(from & 1) nodekey(&key, now->path[level(from)]);
  unseal(commit, from & 1 ? &key : &me->leaf, "UpdatePathNode", view(ctx), enc, box);
  for(uz i= first; i < n; ++i) {
   memcpy(s->path[level(steps[i].node)], commit, 32);
   next(commit, commit, "path");
  }
 }
 get(&in);
 wire.len-= in.len;
 const bin tag= get(&in);
 advance(s, me, now, commit, root, wire, joiner);
 if(same(tag, s->tag + 1, 32)) return s;
 mlsfree(s);
 return nullptr;
}
static mlsgroup *mlsjoin(const mlskeys *me, bin in) {
 mlsgroup *s= fresh(nullptr);
 blob plain= {};
 defer free(plain.buf);
 bin nodes[nodecap], enc= {}, box= {}, path= {};
 u8 id[32], secrets[128];
 ref(id, "KeyPackage Reference", view(&me->package));
 cut(&in, 2);
 bin list= get(&in);
 const bin sealed= get(&in);
 while(list.len) {
  const bin to= get(&list), a= get(&list), c= get(&list);
  if(!same(to, id, 32)) continue;
  enc= a;
  box= c;
 }
 bin open= {secrets, unseal(secrets, &me->init, "Welcome", sealed, enc, box)};
 const bin joiner= get(&open);
 if(take(&open, 1)) path= get(&open);
 if(joiner.len == 32) sealedbox(&plain, joiner.data, sealed, false);
 bin info= view(&plain), ctx= info;
 cut(&info, 4);
 get(&info);
 s->epoch= take(&info, 8);
 get(&info);
 const bin last= get(&info);
 get(&info);
 ctx.len-= info.len;
 add(&s->ctx, ctx);
 for(bin exts= get(&info); exts.len;) {
  const u64 kind= take(&exts, 2);
  bin ext= get(&exts);
  if(kind == 2) add(&s->tree, get(&ext));
 }
 const bin tag= get(&info);
 const uz who= take(&info, 4);
 if(last.len != 32) goto bad;
 memcpy(s->confirmed, last.data, 32);
 derive(s, me, joiner.data);
 if(!same(tag, s->tag + 1, 32)) goto bad;
 readtree(view(&s->tree), nodes);
 const bin own= packed(view(&me->package));
 while(s->self < leafcap && !same(nodes[2 * s->self], own.data, own.len)) ++s->self;
 if(s->self == leafcap) goto bad;
 if(path.len != 32) return s;
 u8 secret[32];
 memcpy(secret, path.data, 32);
 for(uz node= meet(2 * s->self, 2 * who); node < nodecap; node= up(node)) {
  if(!nodes[node].len) continue;
  memcpy(s->path[level(node)], secret, 32);
  next(secret, secret, "path");
 }
 return s;
bad:
 mlsfree(s);
 return nullptr;
}
typedef struct {
 aead aead;
 u8 secret[32];
 u32 next;
} sender;
struct davectx {
 struct vconn *voice;
 mlskeys me;
 mlsgroup *group, *pending;
 mlsprop *queue;
 sender audio;
 bool fresh;
 int transition;
 u16 version, coming;
};
static void ratchet(sender *s) {
 u8 key[16], round[4];
 writebe32(round, s->next >> 24);
 mlsexpand(key, 16, s->secret, "key", (bin){round, 4});
 mlsexpand(s->secret, 32, s->secret, "secret", (bin){round, 4});
 aeadinit(&s->aead, key, 16, 8);
}
static void adopt(davectx *c, mlsgroup *group) {
 if(c->pending != group) mlsfree(c->pending);
 mlsfree(c->group);
 c->pending= nullptr;
 c->group= group;
 while(c->queue) {
  mlsprop *p= c->queue;
  c->queue= p->next;
  free(p);
 }
}
davectx *davenew(u64 user, u64 channel, struct vconn *v) {
 davectx *c= malloc(sizeof(*c));
 *c= (davectx){.voice= v, .me= {.user= user, .channel= channel}};
 return c;
}
bool daveready(const davectx *c) { return !c->version || c->audio.next; }
void davesess(davectx *c, u16 version) {
 adopt(c, nullptr);
 c->audio= (sender){};
 c->fresh= false;
 mlsdrop(&c->me);
 c->version= c->coming= version;
 if(!version) return;
 freshkeys(&c->me);
 davesend(c->voice, 26, c->me.package.buf, c->me.package.len);
}
void davefree(davectx *c) {
 if(!c) return;
 davesess(c, 0);
 free(c->me.ext.buf);
 free(c);
}
void daverun(davectx *c, int id) {
 if(id != c->transition) return;
 if(!c->coming) davesess(c, 0);
 if(!c->fresh) return;
 c->fresh= false;
 c->audio.next= 1;
 memcpy(c->audio.secret, c->group->media, 32);
 ratchet(&c->audio);
}
void daveprep(davectx *c, int id, u16 version) {
 c->transition= id;
 c->coming= version;
 if(id) davereply(c->voice, 23, id);
 else daverun(c, id);
}
static void propose(davectx *c, bin in) {
 if(!c->group) c->group= mlsstart(&c->me);
 mlsoffer(&c->queue, c->group->epoch, in);
 mlsfree(c->pending);
 c->pending= nullptr;
 if(!c->queue) return;
 blob out= {};
 c->pending= mlscommit(&c->me, c->group, c->queue, &out);
 davesend(c->voice, 28, out.buf, out.len);
 free(out.buf);
}
void daveread(davectx *c, u8 op, const u8 *data, uz n) {
 bin in= {data, n};
 if(op == 25) mlssender(&c->me, in);
 if(op == 27) propose(c, in);
 if(op != 30 && (op != 29 || !c->group)) return;
 const u16 id= readbe16(data);
 in= (bin){data + 2, n - 2};
 mlsgroup *group= c->pending;
 if(op == 30) group= mlsjoin(&c->me, in);
 else if(!group || memcmp(in.data + in.len - 66, group->tag, 33)) group= mlsapply(&c->me, c->group, c->queue, in);
 if(!group) {
  davereply(c->voice, 31, id);
  davesess(c, 1);
  return;
 }
 if(group->leaf.set) c->me.leaf= group->leaf;
 adopt(c, group);
 c->fresh= true;
 daveprep(c, id, 1);
}
uz daveseal(davectx *c, const u8 *opus, uz n, u8 *out) {
 if(!c->version) {
  memcpy(out, opus, n);
  return n;
 }
 u32 t= c->audio.next;
 if(!(t & 0xffffff)) ratchet(&c->audio);
 ++c->audio.next;
 u8 nonce[12]= {};
 memcpy(nonce + 8, &t, 4);
 uz len= aeadseal(&c->audio.aead, out, nonce, opus, n, nullptr, 0);
 for(; t > 127; t>>= 7) out[len++]= (u8)(t | 128);
 out[len++]= (u8)t;
 out[len]= (u8)(len - n + 3);
 out[++len]= 250;
 out[++len]= 250;
 return len + 1;
}
