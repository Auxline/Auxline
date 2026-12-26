// SPDX-License-Identifier: Apache-2.0
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;
typedef struct file {
 u64 magic, abi;
 u16 type, machine;
 u32 version;
 u64 entry, segs, secs;
 u32 flags;
 u16 size, segsize, segcount, secsize, count, names;
} file;
typedef struct seg {
 u32 type, flags;
 u64 off, addr, phys, filesize, size, align;
} seg;
typedef struct sec {
 u32 count, type;
 u64 flags;
 union {
  u64 addr;
  struct sec *twin;
 };
 u8 *data;
 u64 size;
 union {
  struct { u32 link, info; };
  struct rel *rels;
 };
 u32 align, part;
 union {
  u64 step;
  struct sec *next;
 };
} sec;
typedef struct sym {
 u32 name;
 u8 kind, other;
 u16 index;
 u64 value;
 sec *sec;
} sym;
typedef struct rel {
 u32 off, kind;
 union {
  struct { u32 type, index; };
  sym *sym;
  sec *to;
 };
 u64 add;
} rel;
typedef struct lit {
 struct lit *next;
 rel *rel;
 sec sec;
} lit;
enum { base = 0x400000, writable = 1, code = 4, merge = 0x10, text = 0x20, tls = 0x400, slots = 1 << 14, longest = 4096 };
static struct {
 u8 *names[slots];
 sym *defs[slots];
 lit lits[1 << 18], *bysize[longest + 64], *byend[256];
 sec *live[1 << 16], *later[1 << 16], *picks[1 << 16], *seen[longest];
 u32 named[slots], livecount, latercount, litcount, pickcount, part, tlssize;
 u8 out[1 << 26], in[1 << 26];
} *const g = (void *)0x10000000;
#ifdef __x86_64__
enum { machine = 62, calls = 2, page = 0x1000, sys_read = 0, sys_write = 1, sys_exit = 60 };
__asm__(".quad 0x10102464c457f, 0, 0x1003e0002, 0x4000b0, 64, 0, 0x38004000000000, 2\n"
        ".quad 0x500000001, 0, 0x400000, 0, 0x4000, 0x4000, 0x1000\n"
        ".quad 0x600000001, 0, 0x10000000, 0, 0, 0x10000000, 0x1000\n"
        "mov %rsp, %rdi\n call start\n");
static long sys(long n, long a, const void *b, u64 c) {
 long r;
 __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
 return r;
}
#else
enum { machine = 183, calls = 141, page = 0x10000, sys_read = 63, sys_write = 64, sys_exit = 93 };
__asm__(".quad 0x10102464c457f, 0, 0x100b70002, 0x4000b0, 64, 0, 0x38004000000000, 2\n"
        ".quad 0x500000001, 0, 0x400000, 0, 0x4000, 0x4000, 0x10000\n"
        ".quad 0x600000001, 0, 0x10000000, 0, 0, 0x10000000, 0x10000\n"
        "mov x0, sp\n bl start\n");
static long sys(long n, long a, const void *b, u64 c) {
 register long x8 __asm__("x8") = n, x0 __asm__("x0") = a, x1 __asm__("x1") = (long)b, x2 __asm__("x2") = (long)c;
 __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
 return x0;
}
#endif
static u32 length(const u8 *s) {
 u32 n = 1;
 while(*s++) ++n;
 return n;
}
static bool equal(const u8 *a, const u8 *b, u64 n) {
 while(n && *a == *b) ++a, ++b, --n;
 return !n;
}
static void copy(u8 *out, const u8 *in, u64 n) {
 while(n) *out++ = *in++, --n;
}
static u32 slot(u8 *name) {
 const u32 size = length(name);
 u64 hash = 0;
 for(u32 i = 0; i < size; ++i) hash = (hash ^ name[i]) * 0x9e3779b97f4a7c15;
 for(u32 i = hash >> 50;; i = (i + 1) % slots) {
  if(!g->names[i]) g->names[i] = name;
  if(equal(g->names[i], name, size)) return i;
 }
}
static u8 *load(u8 *in) {
 const file *f = (file *)in;
 sec *secs = (sec *)(in + f->secs), *end = secs + f->count;
 for(sec *s = secs; s < end; ++s) s->count = 0, s->data += (u64)in;
 for(sec *s = secs; s < end; ++s)
  if(s->type == 2) {
   for(sym *y = (sym *)s->data; (u8 *)y < s->data + s->size; ++y) {
    y->sec = secs + y->index;
    if(y->kind < 16 && y->kind != 2) continue;
    y->name = slot(secs[s->link].data + y->name);
    if(!y->index) continue;
    if(y->kind >= 16) g->defs[y->name] = y;
    if(!g->named[y->name]) continue;
    y->sec->part = g->named[y->name];
    g->picks[g->pickcount++] = y->sec;
   }
  } else if(s->type == 4) {
   sec *t = secs + s->info;
   sym *syms = (sym *)secs[s->link].data;
   t->rels = (rel *)s->data;
   t->count = (u32)(s->size / sizeof(rel));
   for(rel *r = t->rels; r < t->rels + t->count; ++r) r->kind = r->type, r->sym = syms + r->index;
  }
 return (u8 *)end;
}
static void mark(sec *s) {
 if(s->twin || s->part) return;
 s->twin = s;
 s->part = g->part;
 g->live[g->livecount++] = s;
 for(rel *r = s->rels; r < s->rels + s->count; ++r) {
  const sym *y = r->sym->index ? r->sym : g->defs[r->sym->name];
  if(!y) {
   u8 *name = g->names[r->sym->name];
   const u32 size = length(name);
   name[size - 1] = '\n';
   sys(sys_write, 2, name, size);
   sys(sys_exit, 1, 0, 0);
  }
  sec *t = r->to = y->sec;
  if(!(t->flags & merge) || t->align > t->step) {
   r->add += y->value;
   if(t->flags & code && r->kind / 2 != calls) g->later[g->latercount++] = t;
   else mark(t);
   continue;
  }
  u8 *data = t->data + y->value;
  if((y->kind & 15) == 3) data += r->add, r->add = 0;
  const u32 size = t->flags & text ? length(data) : (u32)t->step;
  lit *l = &g->lits[g->litcount++], **head = &g->bysize[!(t->flags & text) ? longest + size : size < longest ? size : longest];
  *l = (lit){*head, r, {.type = 1, .flags = 2, .part = g->part, .twin = &l->sec, .data = data, .size = size, .align = (u32)t->step}};
  *head = l;
 }
}
static void store(lit *l) {
 const sec *s = &l->sec;
 lit **head = &g->byend[s->size > 1 ? s->data[s->size - 2] : 0], *t = *head;
 while(t && !(t->sec.size >= s->size && equal(t->sec.data + t->sec.size - s->size, s->data, s->size))) t = t->next;
 if(!t) {
  l->next = *head;
  *head = t = l;
  g->live[g->livecount++] = &l->sec;
 }
 if(t->sec.part > s->part) t->sec.part = s->part;
 l->rel->to = &t->sec;
 l->rel->add += t->sec.size - s->size;
}
static bool same(const sec *a, const sec *b) {
 if(a->size != b->size || a->count != b->count) return false;
 for(u32 i = 0; i < a->count; ++i) {
  const rel *r = &a->rels[i], *q = &b->rels[i];
  if(r->off != q->off || r->kind != q->kind || r->to != q->to || r->add != q->add) return false;
 }
 return equal(a->data, b->data, a->size);
}
static bool fold(void) {
 const u32 count = g->livecount;
 for(u32 i = 0; i < longest; ++i) g->seen[i] = 0;
 g->livecount = 0;
 for(u32 i = 0; i < count; ++i) {
  sec *s = g->live[i], **head = &g->seen[s->size % longest], *t = s->flags & writable ? 0 : *head;
  while(t && !same(t, s)) t = t->next;
  if(t) {
   if(t->align < s->align) t->align = s->align;
   s->twin = t;
  } else {
   s->next = *head;
   *head = g->live[g->livecount++] = s;
  }
 }
 for(u32 i = 0; i < g->livecount; ++i)
  for(rel *r = g->live[i]->rels; r < g->live[i]->rels + g->live[i]->count; ++r) r->to = r->to->twin;
 return g->livecount < count;
}
static u32 kind(const sec *s) { return s->flags & tls ? 4 : s->flags & writable ? 2 + (s->type == 8) : !(s->flags & code); }
static u64 layout(u32 want, u32 part, u64 at) {
 for(u32 i = 0; i < g->livecount; ++i) {
  sec *s = g->live[i];
  if(kind(s) != want || s->part > part || s->twin != s) continue;
  s->addr = (at + s->align - 1) & -(u64)s->align;
  at = s->addr + s->size;
 }
 return at;
}
static seg *split(seg *l, u64 at) {
 l->filesize = l->size = at - l->addr;
 l[1] = (seg){1, 5, l->off + l->size, at + page, 0, 0, 0, page};
 return l + 1;
}
static void patch(u8 *out, u64 at, u64 to, u32 kind) {
#ifdef __x86_64__
 switch(kind) {
 case 1: *(u64 *)out = to; return;
 case 2:
 case 4: to -= at; break;
 case 10:
 case 11: break;
 case 23: to -= g->tlssize; break;
 default: __builtin_trap();
 }
 *(u32 *)out = (u32)to;
#else
 u32 *op = (u32 *)out;
 switch(kind) {
 case 257: *(u64 *)out = to; return;
 case 275: to = (to >> 12) - (at >> 12), *op |= (u32)((to & 3) << 29 | (to >> 2 & 0x7ffff) << 5); return;
 case 282:
 case 283: *op |= (to - at) >> 2 & 0x3ffffff; return;
 case 277:
 case 278: break;
 case 284:
 case 285:
 case 286: to = (to & 0xfff) >> (kind - 283); break;
 case 299: to = (to & 0xfff) >> 4; break;
 case 549: to = (to + 16) >> 12; break;
 case 551: to += 16; break;
 default: __builtin_trap();
 }
 *op |= (to & 0xfff) << 10;
#endif
}
[[gnu::used]] static void start(long *args) {
 u8 **names = (u8 **)args + 1;
 const u32 count = (u32)args[0];
 u32 segs = 3, kept = 0;
 for(u32 i = 1; i < count; ++i) g->named[slot(names[i])] = i, segs += names[i][0] == '-';
 u8 *end = g->in;
 for(long n; (n = sys(sys_read, 0, end, 1 << 26)); end += n);
 for(u8 *in = g->in; in < end;) in = load(in);
 u64 name = 0x74726174735f;
 const sym *entry = g->defs[slot((u8 *)&name)];
 mark(entry->sec);
 for(u32 i = 1; i < count; ++i) {
  if(names[i][0] == '-') {
   while(g->part && g->latercount > kept) mark(g->later[--g->latercount]);
   kept = g->latercount;
   ++g->part;
  }
  for(u32 j = 0; j < g->pickcount; ++j) {
   sec *s = g->picks[j];
   if(s->twin || s->part != i) continue;
   s->part = 0;
   mark(s);
  }
 }
 while(g->latercount) mark(g->later[--g->latercount]);
 for(u32 i = longest + 64; i--;)
  for(lit *l = g->bysize[i], *next; l; l = next) next = l->next, store(l);
 while(fold());
 file *f = (file *)g->out;
 seg *all = (seg *)(f + 1), *l = all;
 u64 at = base + sizeof(file) + segs * sizeof(seg);
 *l = (seg){1, 5, 0, base, 0, 0, 0, page};
 for(u32 i = 0; i <= g->part; ++i) {
  if(i) l = split(l, at), at = l->addr;
  at = layout(1, i, layout(0, i, at));
 }
 l = split(l, at);
 l->flags = 6;
 at = layout(2, g->part, l->addr);
 l->filesize = at - l->addr;
 l->size = layout(3, g->part, at) - l->addr;
 g->tlssize = (u32)(layout(4, g->part, 0) + 15) & -16U;
 l[1] = (seg){7, 4, 0, 0, 0, 0, g->tlssize, 16};
 *f = (file){0x10102464c457f, 0, 2, machine, 1, entry->sec->addr + entry->value, sizeof(file), 0, 0, sizeof(file), sizeof(seg), (u16)segs, 0, 0, 0};
 for(u32 i = 0; i < g->livecount; ++i) {
  const sec *s = g->live[i];
  if(s->type == 8) continue;
  if(s->flags & tls) __builtin_trap();
  const seg *in = all;
  while(s->addr >= in->addr + in->size) ++in;
  u8 *out = g->out + in->off + s->addr - in->addr;
  copy(out, s->data, s->size);
  for(const rel *r = s->rels; r < s->rels + s->count; ++r) patch(out + r->off, s->addr + r->off, r->to->addr + r->add, r->kind);
 }
 sys(sys_write, 1, g->out, l->off + l->filesize);
 sys(sys_exit, 0, 0, 0);
}
